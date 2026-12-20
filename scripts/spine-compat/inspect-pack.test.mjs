import assert from "node:assert/strict";
import { mkdtemp, mkdir, rm, symlink, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import test from "node:test";
import { inspectPack } from "./inspect-pack.mjs";

const cli = fileURLToPath(new URL("./inspect-pack.mjs", import.meta.url));

async function fixture(t, version = "4.3.26", pages = ["hero.png"]) {
    const root = await mkdtemp(path.join(tmpdir(), "dms-spine-pack-"));
    t.after(() => rm(root, { recursive: true, force: true }));
    await mkdir(path.join(root, "spine"));
    await writeFile(path.join(root, "spine/hero.json"), JSON.stringify({
        skeleton: { spine: version },
        skins: [{ name: "body" }, { name: "hand" }],
        animations: { idle: {}, toggle: {} }
    }));
    await writeFile(path.join(root, "spine/hero.atlas"), "\n" + pages.map(page =>
        `${page}\nsize: 1, 1\nfilter: Linear, Linear\nhead\n  bounds: 0, 0, 1, 1\n`
    ).join("\n"));
    for (const page of pages) {
        if (!page.includes(".."))
            await writeFile(path.join(root, "spine", page), "texture fixture");
    }
    return root;
}

test("reads raw exports and every atlas page without trusting models.json", async t => {
    const root = await fixture(t, "4.3.26", ["hero.png", "hero_2.png"]);
    await writeFile(path.join(root, "models.json"), JSON.stringify([{ name: "hero", spine: "4.2.43" }]));
    const report = await inspectPack(root);
    assert.equal(report.status, "preflight-passed");
    assert.equal(report.renderValidated, false);
    assert.deepEqual(report.models.map(model => ({
        name: model.name, exportVersion: model.exportVersion,
        runtimeFamily: model.runtimeFamily, exportSupported: model.exportSupported,
        skins: model.skins, animations: model.animations, pages: model.pages
    })), [{
        name: "hero", exportVersion: "4.3.26", runtimeFamily: "4.3", exportSupported: true,
        skins: ["body", "hand"], animations: ["idle", "toggle"], pages: ["hero.png", "hero_2.png"]
    }]);
});

test("downgrade intermediate files remain unsupported even with a recognized family", async t => {
    const root = await fixture(t, "4.2-from-4.3.26");
    const report = await inspectPack(root);
    const model = report.models[0];
    assert.equal(report.status, "blocked");
    assert.equal(model.runtimeFamily, "4.2");
    assert.equal(model.exportSupported, false);
    assert.match(model.issues.join(" "), /re-export/i);
});

test("unknown and missing export versions cannot pass preflight", async t => {
    for (const version of ["9.0.1", "4.3-custom", null]) {
        const root = await fixture(t, version);
        const report = await inspectPack(root);
        assert.equal(report.status, "blocked");
        assert.equal(report.models[0].exportSupported, false);
        assert.match(report.models[0].issues.join(" "), /version/i);
    }
});

test("a missing second atlas page identifies the missing file", async t => {
    const root = await fixture(t, "4.3.26", ["hero.png", "hero_2.png"]);
    await rm(path.join(root, "spine/hero_2.png"));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /hero_2\.png/);
});

test("malformed raw JSON reports its model rather than crashing the whole pack", async t => {
    const root = await fixture(t);
    await writeFile(path.join(root, "spine/hero.json"), "{broken");
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.equal(report.models[0].name, "hero");
    assert.match(report.models[0].issues.join(" "), /hero\.json.*JSON/i);
});

test("missing or empty atlases fail clearly", async t => {
    const root = await fixture(t);
    await rm(path.join(root, "spine/hero.atlas"));
    let report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /hero\.atlas/);
    await writeFile(path.join(root, "spine/hero.atlas"), "\n");
    report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /atlas.*page/i);
});

test("atlas pages cannot escape the material pack", async t => {
    const root = await fixture(t, "4.3.26", ["../../outside.png"]);
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /outside.*pack|unsafe/i);
});

test("atlas texture symlinks cannot bypass pack containment", async t => {
    const root = await fixture(t);
    const outside = await mkdtemp(path.join(tmpdir(), "dms-spine-outside-"));
    t.after(() => rm(outside, { recursive: true, force: true }));
    await writeFile(path.join(outside, "texture.png"), "outside texture");
    await rm(path.join(root, "spine/hero.png"));
    await symlink(path.join(outside, "texture.png"), path.join(root, "spine/hero.png"));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /symlink.*outside/i);
});

test("a spine directory symlink cannot expose files outside the pack", async t => {
    const root = await fixture(t);
    const outside = await fixture(t);
    await rm(path.join(root, "spine"), { recursive: true });
    await symlink(path.join(outside, "spine"), path.join(root, "spine"));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.equal(report.models.length, 0);
    assert.match(report.issues.join(" "), /outside/i);
});

test("an atlas file symlink cannot expose files outside the pack", async t => {
    const root = await fixture(t);
    const outside = await fixture(t);
    await rm(path.join(root, "spine/hero.atlas"));
    await symlink(path.join(outside, "spine/hero.atlas"), path.join(root, "spine/hero.atlas"));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /atlas.*outside/i);
});

test("JSON links inside the pack are inspected rather than silently omitted", async t => {
    const root = await fixture(t);
    await writeFile(path.join(root, "intermediate.json"), JSON.stringify({
        skeleton: { spine: "4.2-from-4.3.26" }, skins: [{ name: "default" }], animations: { idle: {} }
    }));
    await symlink(path.join(root, "intermediate.json"), path.join(root, "spine/alias.json"));
    await writeFile(path.join(root, "spine/alias.atlas"), "hero.png\nsize: 1, 1\nhead\n  bounds: 0, 0, 1, 1\n");
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.deepEqual(report.models.map(model => model.name), ["alias", "hero"]);
    assert.equal(report.models[0].exportVersion, "4.2-from-4.3.26");
});

test("JSON links outside the pack are reported and blocked", async t => {
    const root = await fixture(t);
    const outside = await fixture(t);
    await symlink(path.join(outside, "spine/hero.json"), path.join(root, "spine/alias.json"));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models.find(model => model.name === "alias").issues.join(" "), /JSON.*outside/i);
});

test("invalid skin and animation metadata yields a report instead of a rejected promise", async t => {
    const root = await fixture(t);
    await writeFile(path.join(root, "spine/hero.json"), JSON.stringify({
        skeleton: { spine: "4.3.26" }, skins: [null, { name: 1 }], animations: ["idle"]
    }));
    const report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.models[0].issues.join(" "), /skin/i);
    assert.match(report.models[0].issues.join(" "), /animation/i);
});

test("an absent or empty spine directory is not treated as a successful pack", async t => {
    const root = await fixture(t);
    await rm(path.join(root, "spine"), { recursive: true });
    let report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.issues.join(" "), /spine/i);
    await mkdir(path.join(root, "spine"));
    report = await inspectPack(root);
    assert.equal(report.status, "blocked");
    assert.match(report.issues.join(" "), /no.*JSON/i);
});

test("CLI returns machine-readable failure and distinguishes structure from rendering", async t => {
    const root = await fixture(t, "4.2-from-4.3.26");
    const result = spawnSync(process.execPath, [cli, root], { encoding: "utf8" });
    assert.equal(result.status, 1);
    const report = JSON.parse(result.stdout);
    assert.equal(report.check, "structure-only");
    assert.equal(report.renderValidated, false);
    assert.equal(report.models[0].exportVersion, "4.2-from-4.3.26");
});

test("CLI succeeds for supported exports and gives a usage error without a path", async t => {
    const root = await fixture(t, "4.2.43");
    const valid = spawnSync(process.execPath, [cli, root], { encoding: "utf8" });
    assert.equal(valid.status, 0);
    assert.equal(JSON.parse(valid.stdout).status, "preflight-passed");
    const missing = spawnSync(process.execPath, [cli], { encoding: "utf8" });
    assert.equal(missing.status, 2);
    assert.match(missing.stderr, /usage/i);
});
