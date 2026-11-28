.pragma library

// Secondary rows are intentionally represented as ordinary timeline parts.
// This keeps playback, scrolling and provider caching on the native path while
// allowing old providers to omit the optional fields entirely.
function secondaryRole(line) {
    const role = typeof line?.secondaryRole === "string" ? line.secondaryRole : "";
    if (role === "translation" || role === "pronunciation")
        return role;

    const voice = typeof line?.voice === "string" ? line.voice : "";
    if (voice === "dms-translation" || voice === "translation")
        return "translation";
    if (voice === "dms-pronunciation" || voice === "pronunciation")
        return "pronunciation";
    return "";
}

function textValue(value) {
    return typeof value === "string" ? value.trim() : "";
}

function withSecondaryLines(source) {
    const result = [];
    for (const line of source ?? []) {
        if (!line || typeof line !== "object")
            continue;
        if (typeof line.x !== "string" || !line.x.trim())
            continue;

        const role = secondaryRole(line);
        result.push(Object.assign({}, line, { secondaryRole: role }));
        if (role !== "")
            continue;

        for (const secondary of ["translation", "pronunciation"]) {
            const text = textValue(line[secondary]);
            if (!text)
                continue;
            result.push(Object.assign({}, line, {
                x: text,
                w: [],
                voice: "",
                secondaryRole: secondary,
                background: false,
                group: Number.isInteger(line.group) && line.group > 0 ? line.group : 0
            }));
        }
    }
    return result;
}

function secondaryVisible(role, showTranslation, showPronunciation) {
    if (role === "translation")
        return showTranslation === true;
    if (role === "pronunciation")
        return showPronunciation === true;
    return true;
}

function usesWordTiming(part, synced, secondary) {
    return synced === true && secondary !== true && part?.w?.length > 0 && typeof part.w.map === "function";
}

function karaokeWordState(wordTime, sampleTime, highlighted) {
    if (highlighted !== true || !Number.isFinite(wordTime) || !Number.isFinite(sampleTime))
        return "future";
    return wordTime <= sampleTime ? "sung" : "future";
}

// Keep the running intro anchor when a synced clock is already active or when
// initial MPRIS Position still lags at 0 right after a track switch.
function shouldKeepRunningAnchor(previouslySynced, positionTrusted, anchorPlaying, sampledPosition, elapsedSinceTrackChange, tolerance, restartHold) {
    if (previouslySynced === true)
        return true;
    return positionTrusted !== true && anchorPlaying === true && sampledPosition <= tolerance && elapsedSinceTrackChange < restartHold;
}

// Only hold playback display as a potential track-change restart after the
// current track's position clock has already been established as trusted.
function shouldNoteRestart(positionTrusted, observed, currentTime, elapsedSinceTrackChange, trackStartSlack, tolerance, restartHold) {
    if (positionTrusted !== true)
        return false;
    if (observed >= trackStartSlack || observed >= currentTime - tolerance)
        return false;
    return elapsedSinceTrackChange >= restartHold;
}

