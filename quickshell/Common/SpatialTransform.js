.pragma library

function clamp(v, lo, hi) {
    const n = Number(v);
    if (!isFinite(n))
        return lo;
    return Math.max(lo, Math.min(hi, n));
}

function degToRad(deg) {
    return (Number(deg) || 0) * Math.PI / 180;
}

function defaultQuad() {
    return [0, 0, 1, 0, 1, 1, 0, 1];
}

function normalizeQuad(raw) {
    if (!Array.isArray(raw) || raw.length !== 8)
        return defaultQuad();
    const out = [];
    for (let i = 0; i < 8; i++)
        out.push(clamp(raw[i], 0.0, 1.0));
    return out;
}

function isIdentityQuad(raw, eps) {
    if (!Array.isArray(raw) || raw.length !== 8)
        return true;
    const tol = eps === undefined ? 1e-4 : eps;
    const id = defaultQuad();
    for (let i = 0; i < 8; i++) {
        if (Math.abs((Number(raw[i]) || 0) - id[i]) > tol)
            return false;
    }
    return true;
}

function quadArea(q) {
    let area = 0;
    for (let i = 0; i < 4; ++i) {
        const j = (i + 1) % 4;
        area += q[i * 2] * q[j * 2 + 1] - q[j * 2] * q[i * 2 + 1];
    }
    return area * 0.5;
}

function isConvexPositive(q) {
    if (!Array.isArray(q) || q.length !== 8)
        return false;
    for (let i = 0; i < 4; ++i) {
        const ax = q[i * 2], ay = q[i * 2 + 1];
        const bx = q[((i + 1) % 4) * 2], by = q[((i + 1) % 4) * 2 + 1];
        const cx = q[((i + 2) % 4) * 2], cy = q[((i + 2) % 4) * 2 + 1];
        if ((bx - ax) * (cy - by) - (by - ay) * (cx - bx) <= 0.008)
            return false;
    }
    return quadArea(q) >= 0.03;
}

// Projects canonical [0,1]^2 corners through 3D Euler angles + perspective into a [0,1]^2 quad.
function quadFromEuler(opts) {
    const o = opts || {};
    const w = Math.max(1, Number(o.width) || 1);
    const h = Math.max(1, Number(o.height) || 1);
    const aspect = w / h;

    const pitch = -degToRad(clamp(o.pitchDeg ?? 24, -75, 75));
    const yaw = degToRad(clamp(o.yawDeg ?? 0, -75, 75));
    const roll = degToRad(clamp(o.rollDeg ?? 0, -180, 180));

    const perspStrength = clamp((o.perspectivePct ?? 100) / 100, 0.1, 2.5);
    const userScale = clamp((o.scalePct ?? 100) / 100, 0.4, 1.5);
    const autoFit = o.autoFit !== false;
    const reflection = clamp((o.reflectionPct ?? 0) / 100, 0, 1);

    const cx = Math.cos(pitch), sx = Math.sin(pitch);
    const cy = Math.cos(yaw), sy = Math.sin(yaw);
    const cz = Math.cos(roll), sz = Math.sin(roll);

    const rx_x = cy, rx_y = 0, rx_z = -sy;
    const ry_x = sx * sy, ry_y = cx, ry_z = sx * cy;

    const tx = [rx_x * cz - rx_y * sz, rx_x * sz + rx_y * cz, rx_z];
    const ty = [ry_x * cz - ry_y * sz, ry_x * sz + ry_y * cz, ry_z];
    const camDist = (2.6 * Math.max(1.0, 0.72 * aspect)) / Math.max(0.15, perspStrength);

    const extraBottom = reflection > 0.01 ? 0.36 * reflection : 0.0;
    const minY = -1.0;
    const maxY = 1.0 + extraBottom * 2.0;

    let fitScale = 1.0;
    if (autoFit) {
        const fitCorners = [
            [-aspect, minY],
            [aspect, minY],
            [-aspect, maxY],
            [aspect, maxY]
        ];
        let hi = 1.0;
        let lo = 0.05;
        for (let iter = 0; iter < 18; iter++) {
            const s = (lo + hi) * 0.5;
            let fits = true;
            for (let i = 0; i < 4; i++) {
                const lx = fitCorners[i][0] * s;
                const ly = fitCorners[i][1] * s;
                const px = lx * tx[0] + ly * ty[0];
                const py = lx * tx[1] + ly * ty[1];
                const pz = lx * tx[2] + ly * ty[2];
                const denom = camDist + pz;
                if (denom <= 0.15) {
                    fits = false;
                    break;
                }
                const projX = (px * camDist) / denom;
                const projY = (py * camDist) / denom;
                if (Math.abs(projX) > aspect * 0.96 || Math.abs(projY) > 0.96) {
                    fits = false;
                    break;
                }
            }
            if (fits)
                lo = s;
            else
                hi = s;
        }
        fitScale = lo;
    }

    const totalScale = fitScale * userScale;
    const unitCorners = [[-aspect, -1], [aspect, -1], [aspect, 1], [-aspect, 1]];
    const out = [];
    for (let i = 0; i < 4; i++) {
        const lx = unitCorners[i][0] * totalScale;
        const ly = unitCorners[i][1] * totalScale;
        const px = lx * tx[0] + ly * ty[0];
        const py = lx * tx[1] + ly * ty[1];
        const pz = lx * tx[2] + ly * ty[2];
        const denom = Math.max(0.15, camDist + pz);
        const projX = (px * camDist) / denom;
        const projY = (py * camDist) / denom;
        out.push(0.5 + projX / (2.0 * aspect));
        out.push(0.5 + projY * 0.5);
    }
    return out;
}

// Forward 3x3 homography mapping source UV [u, v, 1] -> screen UV [x*w, y*w, w].
function forwardHomography(quad) {
    const q = normalizeQuad(quad);
    const x0 = q[0], y0 = q[1];
    const x1 = q[2], y1 = q[3];
    const x2 = q[4], y2 = q[5];
    const x3 = q[6], y3 = q[7];

    const dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3;
    const dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
    const det = dx1 * dy2 - dx2 * dy1;
    if (Math.abs(det) <= 1e-6)
        return [1, 0, 0, 0, 1, 0, 0, 0, 1];
    const g = (dx3 * dy2 - dx2 * dy3) / det;
    const h = (dx1 * dy3 - dx3 * dy1) / det;
    return [
        x1 - x0 + g * x1, x3 - x0 + h * x3, x0,
        y1 - y0 + g * y1, y3 - y0 + h * y3, y0,
        g, h, 1
    ];
}

// Inverse 3x3 homography mapping screen UV [x, y, 1] -> source texture UV [u*sw, v*sw, sw].
function computeHomography(quad) {
    const m = forwardHomography(quad);
    const a = m[0], b = m[1], c = m[2];
    const d = m[3], e = m[4], f = m[5];
    const g = m[6], h = m[7], k = m[8];

    const A = e * k - f * h;
    const B = -(d * k - f * g);
    const C = d * h - e * g;
    const D = -(b * k - c * h);
    const E = a * k - c * g;
    const F = -(a * h - b * g);
    const G = b * f - c * e;
    const H_cof = -(a * f - c * d);
    const I = a * e - b * d;

    const detH = a * A + b * B + c * C;
    if (!isFinite(detH) || Math.abs(detH) < 1e-7) {
        return {
            invRow0: [1, 0, 0],
            invRow1: [0, 1, 0],
            invRow2: [0, 0, 1]
        };
    }
    const invDet = 1.0 / detH;
    return {
        invRow0: [A * invDet, D * invDet, G * invDet],
        invRow1: [B * invDet, E * invDet, H_cof * invDet],
        invRow2: [C * invDet, F * invDet, I * invDet]
    };
}

function normalizeCapabilities(rawCapabilities, legacySupportsQuad, legacyEditMode) {
    const out = [];
    const pushCap = val => {
        const s = typeof val === "string" ? val.trim().toLowerCase() : "";
        if ((s === "2d" || s === "3d") && out.indexOf(s) === -1)
            out.push(s);
    };
    if (Array.isArray(rawCapabilities)) {
        for (let i = 0; i < rawCapabilities.length; i++)
            pushCap(rawCapabilities[i]);
    } else if (typeof rawCapabilities === "string") {
        pushCap(rawCapabilities);
    }

    if (out.length > 0)
        return { capabilities: out, explicit: true };
    if (legacySupportsQuad === true) {
        const fallback = legacyEditMode === "cube" ? "3d" : "2d";
        return { capabilities: [fallback], explicit: false };
    }
    return { capabilities: [], explicit: false };
}

function resolveSpatialContract(meta) {
    const m = meta || {};
    const legacySupports = m.supportsSpatialQuad === true;
    const legacyEdit = typeof m.spatialEditMode === "string" ? m.spatialEditMode.trim().toLowerCase() : "";
    const norm = normalizeCapabilities(m.spatialCapabilities, legacySupports, legacyEdit);
    const caps = norm.capabilities;
    const supports2d = caps.indexOf("2d") !== -1;
    const supports3d = caps.indexOf("3d") !== -1;

    const reqActive = typeof m.spatialActiveMode === "string" ? m.spatialActiveMode.trim().toLowerCase() : "";
    let activeMode = "";
    if ((reqActive === "2d" || reqActive === "3d") && caps.indexOf(reqActive) !== -1) {
        activeMode = reqActive;
    } else if (legacyEdit === "cube" && supports3d) {
        activeMode = "3d";
    } else if (legacyEdit === "quad" && supports2d) {
        activeMode = "2d";
    } else if (caps.length > 0) {
        activeMode = caps[0];
    }

    let selfManaged = false;
    if (m.spatialSelfManaged === true || m.spatialSelfManaged === false) {
        selfManaged = m.spatialSelfManaged;
    } else if (!norm.explicit && legacySupports) {
        selfManaged = true;
    }

    return {
        capabilities: caps,
        supports2d: supports2d,
        supports3d: supports3d,
        hasAny: caps.length > 0,
        activeMode: activeMode,
        editMode: activeMode === "3d" ? "cube" : "quad",
        selfManaged: selfManaged
    };
}

function resolveHostQuad(config, width, height, liveOverride) {
    if (Array.isArray(liveOverride) && liveOverride.length === 8) {
        return {
            active: true,
            quad: normalizeQuad(liveOverride),
            source: "override"
        };
    }
    const cfg = config || {};
    if (!(cfg.spatialEnabled ?? false)) {
        return {
            active: false,
            quad: defaultQuad(),
            source: "disabled"
        };
    }
    if ((cfg.spatialMode ?? "euler") === "quad") {
        return {
            active: true,
            quad: normalizeQuad(cfg.spatialQuad),
            source: "quad"
        };
    }
    return {
        active: true,
        quad: quadFromEuler({
            width: width,
            height: height,
            pitchDeg: cfg.spatialPitch ?? 24,
            yawDeg: cfg.spatialYaw ?? 0,
            rollDeg: cfg.spatialRoll ?? 0,
            perspectivePct: cfg.spatialPerspective ?? 100,
            scalePct: cfg.spatialScale ?? 100,
            autoFit: cfg.spatialAutoFit !== false,
            reflectionPct: cfg.spatialReflection ?? 0
        }),
        source: "euler"
    };
}
