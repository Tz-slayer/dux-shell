import assert from "node:assert/strict";
import fs from "node:fs";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const effects = loadScript(new URL("../Modules/Plugins/DesktopOverviewEffects.js", import.meta.url));
const qsbDir = new URL("../Shaders/qsb/", import.meta.url);
const fragDir = new URL("../Shaders/frag/", import.meta.url);
const tabQml = fs.readFileSync(new URL("../Modules/Settings/DesktopWidgetsTab.qml", import.meta.url), "utf8");

test("every configured desktop overview effect has compiled shader or minimal fallback", () => {
    const keys = Object.keys(effects.EFFECTS);
    assert.equal(keys.length, 12);
    for (const key of keys) {
        const spec = effects.getEffect(key);
        assert.ok(spec.exitMs > 0 && spec.enterMs > 0, key);
        if (key === "minimal") {
            assert.equal(spec.shader, "");
            continue;
        }
        assert.ok(spec.shader.endsWith(".frag.qsb"), `${key}: ${spec.shader}`);
        assert.ok(fs.existsSync(new URL(spec.shader, qsbDir)), `missing qsb: ${spec.shader}`);
        const fragName = spec.shader.replace(/\.qsb$/, "");
        assert.ok(fs.existsSync(new URL(fragName, fragDir)), `missing frag: ${fragName}`);
    }
    assert.deepEqual(effects.getEffect("nonexistent"), effects.EFFECTS.minimal);
});

test("DesktopWidgetsTab dropdown values stay in sync with DesktopOverviewEffects", () => {
    const match = tabQml.match(/settingKey:\s*"desktopWidgetOverviewAnimation"[\s\S]*?readonly property var values:\s*\[([^\]]+)\]/);
    assert.ok(match, "desktopWidgetOverviewAnimation values array not found");
    const values = [...match[1].matchAll(/"([^"]+)"/g)].map(m => m[1]);
    assert.deepEqual(values.sort(), Object.keys(effects.EFFECTS).sort());
});
