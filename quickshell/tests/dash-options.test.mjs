import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const options = loadScript(new URL("../Modules/DDash/utils/options.js", import.meta.url));
const plain = value => JSON.parse(JSON.stringify(value));

test("isRelevant hides options whose single or compound dependency fails", () => {
    const plainSpec = { key: "playerStyle" };
    assert.equal(options.isRelevant(plainSpec, {}), true);

    const bentoOnly = { key: "cardBackgrounds", when: { key: "playerStyle", value: "bento" } };
    assert.equal(options.isRelevant(bentoOnly, { playerStyle: "bento" }), true);
    assert.equal(options.isRelevant(bentoOnly, { playerStyle: "material" }), false);

    const gatedWave = {
        key: "waveProgress",
        when: [
            { key: "seekbar", value: true },
            { key: "playerStyle", value: "bento" }
        ]
    };
    assert.equal(options.isRelevant(gatedWave, { seekbar: true, playerStyle: "bento" }), true);
    assert.equal(options.isRelevant(gatedWave, { seekbar: false, playerStyle: "bento" }), false);
});

test("sections groups specs by section title in first-seen order", () => {
    assert.deepEqual(plain(options.sections([])), []);

    const unsectioned = options.sections([{ key: "a" }, { key: "b" }]);
    assert.deepEqual(plain(unsectioned), [{ title: "", specs: [{ key: "a" }, { key: "b" }] }]);

    const grouped = options.sections([
        { key: "playerStyle", section: "Style" },
        { key: "artStyle", section: "Artwork" },
        { key: "cardBackgrounds", section: "Style" },
        { key: "lyrics", section: "Lyrics" }
    ]);
    assert.deepEqual(plain(grouped), [
        { title: "Style", specs: [{ key: "playerStyle", section: "Style" }, { key: "cardBackgrounds", section: "Style" }] },
        { title: "Artwork", specs: [{ key: "artStyle", section: "Artwork" }] },
        { title: "Lyrics", specs: [{ key: "lyrics", section: "Lyrics" }] }
    ]);
});
