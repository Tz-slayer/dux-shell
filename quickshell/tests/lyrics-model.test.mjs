import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const model = loadScript(new URL("../Services/LyricsModel.js", import.meta.url));
const desktopModel = loadScript(new URL("../Modules/BuiltinDesktopPlugins/DesktopLyricsModel.js", import.meta.url));

test("normalizes translation and pronunciation without mutating the provider line", () => {
    const source = {
        t: 1,
        e: 3,
        x: "原文",
        w: [],
        translation: "Translation",
        pronunciation: "Pronunciation"
    };

    const lines = model.withSecondaryLines([source]);

    assert.equal(JSON.stringify(lines.map(line => [line.x, line.secondaryRole])), JSON.stringify([
        ["原文", ""],
        ["Translation", "translation"],
        ["Pronunciation", "pronunciation"]
    ]));
    assert.equal(source.secondaryRole, undefined);
    assert.equal(source.x, "原文");
});

test("recognizes LyricFlow TTML compatibility voices as secondary rows", () => {
    const lines = model.withSecondaryLines([
        { t: 1, e: 3, x: "訳", voice: "dms-translation" },
        { t: 1, e: 3, x: "かな", voice: "dms-pronunciation" }
    ]);

    assert.equal(JSON.stringify(lines.map(line => line.secondaryRole)), JSON.stringify(["translation", "pronunciation"]));
});

test("omits provider lyric rows whose text is empty or whitespace", () => {
    const lines = model.withSecondaryLines([
        { t: 1, x: "歌詞" },
        { t: 2, x: "" },
        { t: 3, x: "   \n\t" },
        { t: 4, x: "次の歌詞", translation: "翻訳" }
    ]);

    assert.equal(JSON.stringify(lines.map(line => line.x)), JSON.stringify(["歌詞", "次の歌詞", "翻訳"]));
});

test("uses karaoke sweep only when primary lyrics carry word timestamps", () => {
    assert.equal(model.usesWordTiming({ w: [{ t: 1, x: "word" }] }, true, false), true);
    const qmlWrappedWords = { 0: { t: 1, x: "word" }, length: 1, map: Array.prototype.map };
    assert.equal(model.usesWordTiming({ w: qmlWrappedWords }, true, false), true);
    assert.equal(model.usesWordTiming({ w: [] }, true, false), false);
    assert.equal(model.usesWordTiming({ w: [{ t: 1, x: "translation" }] }, true, true), false);
    assert.equal(model.usesWordTiming({ w: [{ t: 1, x: "word" }] }, false, false), false);
});

test("karaoke state advances one word at its cue without repainting the whole line", () => {
    const cues = [30.941, 31.108, 31.252, 31.452];
    const states = cues.map(start => model.karaokeWordState(start, 31.3, true));

    assert.deepEqual(states, ["sung", "sung", "sung", "future"]);
    assert.equal(model.karaokeWordState(31.252, 31.3, false), "future");
});

test("secondary visibility is controlled independently", () => {
    assert.equal(model.secondaryVisible("translation", true, false), true);
    assert.equal(model.secondaryVisible("translation", false, true), false);
    assert.equal(model.secondaryVisible("pronunciation", false, true), true);
    assert.equal(model.secondaryVisible("", false, false), true);
});

test("desktop lyric window rebases around the active line without underflow", () => {
    assert.equal(desktopModel.windowStartFor(-1), 0);
    assert.equal(desktopModel.windowStartFor(0), 0);
    assert.equal(desktopModel.windowStartFor(1), 0);
    assert.equal(desktopModel.windowStartFor(8), 7);
});

test("desktop lyric rebase ignores stale completion callbacks", () => {
    assert.equal(desktopModel.isCurrentRebase(3, 4), false);
    assert.equal(desktopModel.isCurrentRebase(4, 4), true);
});

test("keeps running intro anchor on background refresh or lagging initial MPRIS position", () => {
    assert.equal(model.shouldKeepRunningAnchor(true, false, true, 0, 2500, 0.05, 1500), true);
    assert.equal(model.shouldKeepRunningAnchor(false, false, true, 0, 500, 0.05, 1500), true);
    assert.equal(model.shouldKeepRunningAnchor(false, false, true, 12.4, 500, 0.05, 1500), false);
    assert.equal(model.shouldKeepRunningAnchor(false, true, true, 0, 500, 0.05, 1500), false);
    assert.equal(model.shouldKeepRunningAnchor(false, false, false, 0, 500, 0.05, 1500), false);
});

test("notes restart only after position clock is trusted", () => {
    assert.equal(model.shouldNoteRestart(false, 0, 1.6, 1600, 5, 0.05, 1500), false);
    assert.equal(model.shouldNoteRestart(true, 0, 45, 20000, 5, 0.05, 1500), true);
    assert.equal(model.shouldNoteRestart(true, 0, 1.6, 1200, 5, 0.05, 1500), false);
    assert.equal(model.shouldNoteRestart(true, 6.0, 45, 20000, 5, 0.05, 1500), false);
});
