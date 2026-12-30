.pragma library

function clamp(v, lo, hi) {
    const n = Number(v);
    if (!isFinite(n))
        return lo;
    return Math.max(lo, Math.min(hi, n));
}

function defaultEnvelope() {
    return {
        edge: "bottom",
        backX: 0,
        backY: -10,
        backW: 84,
        backH: 84,
        distance: 168,
        cellSize: 56
    };
}

function normalizeEnvelope(raw) {
    const e = raw || {};
    const edge = (e.edge === "top" || e.edge === "bottom" || e.edge === "left" || e.edge === "right")
        ? e.edge
        : "bottom";
    return {
        edge: edge,
        backX: clamp(e.backX ?? 0, -60, 60),
        backY: clamp(e.backY ?? -10, -60, 60),
        backW: clamp(e.backW ?? 84, 14, 140),
        backH: clamp(e.backH ?? 84, 14, 140),
        distance: clamp(e.distance ?? 168, 20, 600),
        cellSize: clamp(e.cellSize ?? 56, 20, 120)
    };
}

function computeGridDimensions(alongPx, distancePx, cellSizePx) {
    const cell = clamp(cellSizePx ?? 56, 20, 120);
    const w = Math.max(40, Number(alongPx) || 200);
    const d = clamp(distancePx ?? 168, 20, 600);
    return {
        cellSize: cell,
        distPx: d,
        cols: clamp(Math.round(w / cell), 2, 24),
        rows: clamp(Math.round(d / cell), 1, 10)
    };
}

function computeEnvelope(opts) {
    const o = opts || {};
    if (!o.spatialActive) {
        const rows = Math.max(1, Math.round(o.rows || 1));
        return {
            fx: 0.5, fy: 0.5, fw: 1.0, fh: 1.0,
            bx: 0.5, by: rows > 1 ? 0.42 : 0.47, bw: rows > 1 ? 0.84 : 0.92, bh: rows > 1 ? 0.84 : 0.92,
            reversed: false
        };
    }

    const bx = clamp(0.5 + (Number(o.backX) || 0) / 100, -0.35, 1.35);
    const by = clamp(0.5 + (Number(o.backY) || 0) / 100, -0.35, 1.35);
    const bw = clamp((Number(o.backW) || 68) / 100, 0.14, 1.40);
    const bh = clamp((Number(o.backH) || 68) / 100, 0.14, 1.40);

    return {
        fx: 0.5, fy: 0.5, fw: 1.0, fh: 1.0,
        bx: bx, by: by, bw: bw, bh: bh,
        reversed: (bw * bh) > 1.02
    };
}

function projectPoint(env, u, v, w, width, height) {
    const sf = Math.max(0.05, Math.sqrt(env.fw * env.fh));
    const sb = Math.max(0.05, Math.sqrt(env.bw * env.bh));
    const alpha = (w * sf) / Math.max(1e-4, (1.0 - w) * sb + w * sf);

    const padX = width > 4 ? 1.0 : 0.0;
    const padY = height > 4 ? 1.0 : 0.0;
    const spanX = Math.max(1, width - 2 * padX);
    const spanY = Math.max(1, height - 2 * padY);

    const pfx = padX + (env.fx + (u - 0.5) * env.fw) * spanX;
    const pfy = padY + (env.fy + (0.5 - v) * env.fh) * spanY;
    const pbx = padX + (env.bx + (u - 0.5) * env.bw) * spanX;
    const pby = padY + (env.by + (0.5 - v) * env.bh) * spanY;

    return {
        x: pfx + (pbx - pfx) * alpha,
        y: pfy + (pby - pfy) * alpha
    };
}

function toScreenRect(cxPct, cyPct, wPct, hPct, edgeName) {
    const cxC = 0.5 + (Number(cxPct) || 0) / 100;
    const cyC = 0.5 + (Number(cyPct) || 0) / 100;
    const cw = (Number(wPct) || 84) / 100;
    const ch = (Number(hPct) || 84) / 100;
    if (edgeName === "top")
        return { x: cxC - cw * 0.5, y: (1.0 - cyC) - ch * 0.5, w: cw, h: ch };
    if (edgeName === "left")
        return { x: (1.0 - cyC) - ch * 0.5, y: cxC - cw * 0.5, w: ch, h: cw };
    if (edgeName === "right")
        return { x: cyC - ch * 0.5, y: (1.0 - cxC) - cw * 0.5, w: ch, h: cw };
    return { x: cxC - cw * 0.5, y: cyC - ch * 0.5, w: cw, h: ch };
}

function fromScreenRect(rx, ry, rw, rh, edgeName) {
    const sx = rx + rw * 0.5;
    const sy = ry + rh * 0.5;
    let cxC = sx;
    let cyC = sy;
    let cw = rw;
    let ch = rh;
    if (edgeName === "top") {
        cyC = 1.0 - sy;
    } else if (edgeName === "left") {
        cxC = sy;
        cyC = 1.0 - sx;
        cw = rh;
        ch = rw;
    } else if (edgeName === "right") {
        cxC = 1.0 - sy;
        cyC = sx;
        cw = rh;
        ch = rw;
    }
    return {
        cx: Math.round(clamp((cxC - 0.5) * 100, -60, 60)),
        cy: Math.round(clamp((cyC - 0.5) * 100, -60, 60)),
        w: Math.round(clamp(cw * 100, 14, 140)),
        h: Math.round(clamp(ch * 100, 14, 140))
    };
}
