import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const catalog = loadScript(new URL("../Common/BluetoothDeviceCatalog.js", import.meta.url));

test("resolveForm separates in-ear buds from over-ear headbands including AirPods Max", () => {
    assert.equal(catalog.resolveForm("WF-1000XM4", null), catalog.FORM_IN_EAR);
    assert.equal(catalog.resolveForm("AirPods Pro", null), catalog.FORM_IN_EAR);
    assert.equal(catalog.resolveForm("AirPods Max", null), catalog.FORM_OVER_EAR);
    assert.equal(catalog.resolveForm("WH-1000XM4", "single"), catalog.FORM_OVER_EAR);
    assert.equal(catalog.resolveForm("Sony Unknown", "tws"), catalog.FORM_IN_EAR);
    assert.equal(catalog.resolveForm("Generic Device", null), catalog.FORM_OVER_EAR);
});

test("resolveModelKey never crosses device forms", () => {
    assert.equal(catalog.resolveModelKey("WH-1000XM4", catalog.FORM_OVER_EAR), "wh1000xm4");
    assert.equal(catalog.resolveModelKey("Sony Over-Ear", catalog.FORM_OVER_EAR), "wh1000xm4");
    assert.equal(catalog.resolveModelKey("AirPods Pro", catalog.FORM_IN_EAR), "wf1000xm4");
    assert.equal(catalog.modelBelongsToForm("wh1000xm4", catalog.FORM_IN_EAR), false);
    assert.deepEqual(Array.from(catalog.assetSlots(catalog.FORM_IN_EAR)), ["earbud_l", "earbud_r", "case"]);
    assert.deepEqual(Array.from(catalog.assetSlots(catalog.FORM_OVER_EAR)), ["steady"]);
});

test("level, levelOr, and tone helpers reject null/undefined cleanly", () => {
    assert.equal(catalog.level(null), catalog.NO_LEVEL);
    assert.equal(catalog.level(undefined), catalog.NO_LEVEL);
    assert.equal(catalog.level(84.6), 85);
    assert.equal(catalog.level(130), 100);
    assert.equal(catalog.levelOr(null, 62), 62);
    assert.equal(catalog.batteryTone(15), "error");
    assert.equal(catalog.batteryTone(35), "warning");
    assert.equal(catalog.batteryTone(80), "normal");
    assert.equal(catalog.codecTone("LDAC"), "high");
    assert.equal(catalog.codecTone("AAC"), "standard");
    assert.equal(catalog.codecTone("SBC"), "basic");
});
