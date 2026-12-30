import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const st = loadScript(new URL("../Common/SpatialTransform.js", import.meta.url));
const sf = loadScript(new URL("../Common/SpatialFrustum.js", import.meta.url));

function projectWithInverse(inv, x, y) {
    const sw = inv.invRow2[0] * x + inv.invRow2[1] * y + inv.invRow2[2];
    const u = (inv.invRow0[0] * x + inv.invRow0[1] * y + inv.invRow0[2]) / sw;
    const v = (inv.invRow1[0] * x + inv.invRow1[1] * y + inv.invRow1[2]) / sw;
    return [u, v, sw];
}

test("resolveSpatialContract handles explicit 2d, 3d, dual, and legacy self-managed plugins", () => {
    const plain = st.resolveSpatialContract({});
    assert.deepEqual([...plain.capabilities], []);
    assert.equal(plain.hasAny, false);
    assert.equal(plain.supports2d, false);
    assert.equal(plain.supports3d, false);
    assert.equal(plain.activeMode, "");
    assert.equal(plain.selfManaged, false);

    const host2d = st.resolveSpatialContract({ spatialCapabilities: ["2d"] });
    assert.deepEqual([...host2d.capabilities], ["2d"]);
    assert.equal(host2d.supports2d, true);
    assert.equal(host2d.supports3d, false);
    assert.equal(host2d.activeMode, "2d");
    assert.equal(host2d.editMode, "quad");
    assert.equal(host2d.selfManaged, false);

    const dual = st.resolveSpatialContract({ spatialCapabilities: ["2d", "3d"], spatialActiveMode: "3d" });
    assert.equal(dual.supports2d, true);
    assert.equal(dual.supports3d, true);
    assert.equal(dual.activeMode, "3d");
    assert.equal(dual.editMode, "cube");
    assert.equal(dual.selfManaged, false);

    const legacyQuad = st.resolveSpatialContract({ supportsSpatialQuad: true, spatialEditMode: "quad" });
    assert.deepEqual([...legacyQuad.capabilities], ["2d"]);
    assert.equal(legacyQuad.activeMode, "2d");
    assert.equal(legacyQuad.selfManaged, true);

    const legacyCube = st.resolveSpatialContract({ supportsSpatialQuad: true, spatialEditMode: "cube" });
    assert.deepEqual([...legacyCube.capabilities], ["3d"]);
    assert.equal(legacyCube.activeMode, "3d");
    assert.equal(legacyCube.editMode, "cube");
    assert.equal(legacyCube.selfManaged, true);
});

test("resolveHostQuad prefers live override, then disabled, then quad or euler", () => {
    const customQuad = [0.1, 0.05, 0.9, 0.05, 0.95, 0.9, 0.05, 0.9];
    const overridden = st.resolveHostQuad({ spatialEnabled: false }, 300, 200, customQuad);
    assert.equal(overridden.active, true);
    assert.equal(overridden.source, "override");
    assert.deepEqual([...overridden.quad], customQuad);

    const disabled = st.resolveHostQuad({ spatialEnabled: false }, 300, 200, null);
    assert.equal(disabled.active, false);
    assert.deepEqual([...disabled.quad], [0, 0, 1, 0, 1, 1, 0, 1]);

    const quadMode = st.resolveHostQuad({ spatialEnabled: true, spatialMode: "quad", spatialQuad: customQuad }, 300, 200, null);
    assert.equal(quadMode.active, true);
    assert.equal(quadMode.source, "quad");
    assert.deepEqual([...quadMode.quad], customQuad);

    const eulerMode = st.resolveHostQuad({ spatialEnabled: true, spatialMode: "euler", spatialPitch: 24, spatialYaw: 10 }, 300, 200, null);
    assert.equal(eulerMode.active, true);
    assert.equal(eulerMode.source, "euler");
    assert.equal(st.isConvexPositive(eulerMode.quad), true);
    assert.equal(st.isIdentityQuad(eulerMode.quad), false);
});

test("computeHomography inverts corner projections back to unit square", () => {
    const q = [0.14, 0.08, 0.88, 0.12, 0.95, 0.92, 0.05, 0.86];
    const inv = st.computeHomography(q);
    const expected = [[0, 0], [1, 0], [1, 1], [0, 1]];
    for (let i = 0; i < 4; i++) {
        const [u, v, sw] = projectWithInverse(inv, q[i * 2], q[i * 2 + 1]);
        assert.ok(sw > 0);
        assert.ok(Math.abs(u - expected[i][0]) < 1e-5);
        assert.ok(Math.abs(v - expected[i][1]) < 1e-5);
    }
});

test("isConvexPositive rejects twisted or degenerate quads", () => {
    assert.equal(st.isConvexPositive(st.defaultQuad()), true);
    assert.equal(st.isConvexPositive([0, 0, 1, 1, 1, 0, 0, 1]), false);
    assert.equal(st.isConvexPositive([0.4, 0.4, 0.45, 0.4, 0.45, 0.45, 0.4, 0.45]), false);
});

test("SpatialFrustum screen rect roundtrips across all four dock edges", () => {
    for (const edge of ["bottom", "top", "left", "right"]) {
        const input = { cx: -12, cy: 18, w: 72, h: 64 };
        const rect = sf.toScreenRect(input.cx, input.cy, input.w, input.h, edge);
        const back = sf.fromScreenRect(rect.x, rect.y, rect.w, rect.h, edge);
        assert.deepEqual({ ...back }, input);
    }
});
