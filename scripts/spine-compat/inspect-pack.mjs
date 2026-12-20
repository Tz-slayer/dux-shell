import { readFile, readdir, realpath, stat } from "node:fs/promises";
import path from "node:path";
import { pathToFileURL } from "node:url";

function exportInfo(version) {
    const runtimeFamily = typeof version === "string" ? version.match(/^4\.[23](?=\.|-|$)/)?.[0] ?? null : null;
    if (typeof version === "string" && version.includes("-from-")) {
        return {
            runtimeFamily,
            exportSupported: false,
            issues: [`${version} is an editor downgrade intermediate; import into the matching Spine editor and re-export for runtime use.`]
        };
    }
    const exportSupported = typeof version === "string" && /^4\.[23]\.\d+$/.test(version);
    return {
        runtimeFamily,
        exportSupported,
        issues: exportSupported ? [] : [`Unsupported or missing Spine export version: ${JSON.stringify(version)}.`]
    };
}

function inside(root, target) {
    const relative = path.relative(root, target);
    return relative !== ".." && !relative.startsWith(`..${path.sep}`) && !path.isAbsolute(relative);
}

async function resolveInsidePack(root, file) {
    const resolved = await realpath(file);
    if (!inside(root, resolved)) {
        const error = new Error("Path points outside the material pack");
        error.code = "OUTSIDE_PACK";
        throw error;
    }
    return resolved;
}

function inspectMetadata(data) {
    const validSkins = Array.isArray(data?.skins) && data.skins.every(skin => typeof skin?.name === "string");
    const validAnimations = data?.animations !== null && typeof data?.animations === "object" && !Array.isArray(data.animations);
    return {
        skins: validSkins ? data.skins.map(skin => skin.name) : [],
        animations: validAnimations ? Object.keys(data.animations) : [],
        issues: [
            ...(validSkins ? [] : ["Invalid skins metadata: expected an array of named skins."]),
            ...(validAnimations ? [] : ["Invalid animations metadata: expected a name-to-animation object."])
        ]
    };
}

async function inspectAtlas(root, atlasFile) {
    let content;
    try {
        content = await readFile(await resolveInsidePack(root, atlasFile), "utf8");
    } catch (error) {
        return { pages: [], issues: [`${path.basename(atlasFile)}: cannot read atlas (${error.code}).`] };
    }
    const pages = content.replace(/^\uFEFF/, "").trim().split(/\r?\n\s*\r?\n/)
        .map(section => section.split(/\r?\n/, 1)[0].trim()).filter(Boolean);
    if (!pages.length)
        return { pages, issues: [`${path.basename(atlasFile)}: atlas has no texture pages.`] };
    const checks = await Promise.all(pages.map(async page => {
        const file = path.resolve(path.dirname(atlasFile), page);
        if (!inside(root, file) || path.isAbsolute(page) || page.includes("\\"))
            return `Unsafe atlas page ${page}: points outside the pack or uses a nonportable path.`;
        try {
            if (!inside(root, await realpath(file)))
                return `Unsafe atlas page ${page}: symlink points outside the pack.`;
            if (!(await stat(file)).isFile())
                return `Atlas page ${page}: not a regular file.`;
        } catch (error) {
            return `Atlas page ${page}: cannot read texture (${error.code}).`;
        }
        return null;
    }));
    return { pages, issues: checks.filter(Boolean) };
}

async function inspectModel(root, filename) {
    const name = path.basename(filename, ".json");
    const empty = { name, exportVersion: null, runtimeFamily: null, exportSupported: false, skins: [], animations: [], pages: [] };
    let data;
    try {
        data = JSON.parse(await readFile(await resolveInsidePack(root, path.join(root, "spine", filename)), "utf8"));
    } catch (error) {
        return { ...empty, issues: [`${filename}: cannot read skeleton JSON (${error.code ?? error.name}).`] };
    }
    const exportVersion = data?.skeleton?.spine ?? null;
    const info = exportInfo(exportVersion);
    const metadata = inspectMetadata(data);
    const atlas = await inspectAtlas(root, path.join(root, "spine", `${name}.atlas`));
    return {
        name, exportVersion, runtimeFamily: info.runtimeFamily, exportSupported: info.exportSupported,
        skins: metadata.skins, animations: metadata.animations,
        pages: atlas.pages,
        issues: [...info.issues, ...metadata.issues, ...atlas.issues]
    };
}

export async function inspectPack(directory) {
    const base = {
        check: "structure-only", renderValidated: false,
        note: "Preflight checks export versions and referenced files only; runtime parsing, animation geometry and visual fidelity require separate evaluation."
    };
    let root;
    let files;
    try {
        root = await realpath(directory);
        const spineDirectory = await resolveInsidePack(root, path.join(root, "spine"));
        files = (await readdir(spineDirectory)).filter(file => file.endsWith(".json")).sort();
    } catch (error) {
        return { ...base, status: "blocked", models: [], runtimeFamilies: [], issues: [`Cannot read pack spine directory (${error.code}).`] };
    }
    const models = await Promise.all(files.map(filename => inspectModel(root, filename)));
    const issues = files.length ? [] : ["No skeleton JSON files found in the spine directory."];
    const passed = models.length > 0 && models.every(model => model.exportSupported && !model.issues.length);
    return {
        ...base, status: passed ? "preflight-passed" : "blocked", models,
        runtimeFamilies: [...new Set(models.map(model => model.runtimeFamily).filter(Boolean))].sort(), issues
    };
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
    if (process.argv.length !== 3) {
        process.stderr.write("Usage: node inspect-pack.mjs <material-pack-directory>\n");
        process.exitCode = 2;
    } else {
        const report = await inspectPack(process.argv[2]);
        process.stdout.write(`${JSON.stringify(report, null, 2)}\n`);
        process.exitCode = report.status === "preflight-passed" ? 0 : 1;
    }
}
