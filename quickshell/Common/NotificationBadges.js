.pragma library

function normalizeKey(raw) {
    const key = String(raw || "").trim().toLowerCase();
    if (!key)
        return "";
    if (key.endsWith(".desktop.desktop"))
        return key.slice(0, -8);
    if (key.endsWith(".desktop") && key.split(".").length === 2)
        return key.slice(0, -8);
    return key;
}

function resolvePrimaryKey(wrapper, groupKeyFn, resolveDesktopIdFn) {
    if (!wrapper)
        return "";
    const rawGroup = groupKeyFn ? groupKeyFn(wrapper) : (wrapper.desktopEntry || wrapper.appName || "");
    let primaryKey = normalizeKey(rawGroup);
    if (!primaryKey)
        return "";
    if (wrapper.desktopEntry && resolveDesktopIdFn) {
        const resolved = normalizeKey(resolveDesktopIdFn(wrapper.desktopEntry));
        if (resolved)
            primaryKey = resolved;
    }
    return primaryKey;
}

function buildUnreadCounts(notifications, seenNotifications, groupKeyFn, resolveDesktopIdFn) {
    const counts = {};
    const list = notifications || [];
    const seen = seenNotifications || [];

    for (const wrapper of list) {
        if (!wrapper || !wrapper.notification)
            continue;
        if (seen.length > 0 && seen.indexOf(wrapper) !== -1)
            continue;

        const primaryKey = resolvePrimaryKey(wrapper, groupKeyFn, resolveDesktopIdFn);
        if (!primaryKey)
            continue;

        counts[primaryKey] = (counts[primaryKey] || 0) + 1;
    }

    return counts;
}

function unreadCountForCandidates(counts, candidates) {
    if (!counts || !candidates)
        return 0;

    const checked = {};
    const tryKey = key => {
        if (!key || checked[key])
            return 0;
        checked[key] = true;
        return counts[key] > 0 ? counts[key] : 0;
    };

    for (const raw of candidates) {
        const key = normalizeKey(raw);
        if (!key)
            continue;
        const direct = tryKey(key);
        if (direct > 0)
            return direct;
        const withSuffix = !key.endsWith(".desktop") ? tryKey(key + ".desktop") : 0;
        if (withSuffix > 0)
            return withSuffix;
        const withoutSuffix = key.endsWith(".desktop") ? tryKey(key.slice(0, -8)) : 0;
        if (withoutSuffix > 0)
            return withoutSuffix;
    }

    return 0;
}
