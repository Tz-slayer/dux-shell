.pragma library

function value(spec, stored) {
    switch (spec.type) {
    case "toggle":
        return typeof stored === "boolean" ? stored : spec.def;
    case "choice":
        return spec.choices.some(c => c.value === stored) ? stored : spec.def;
    case "number":
    case "slider":
        if (!Number.isFinite(stored))
            return spec.def;
        return Math.max(spec.min, Math.min(spec.max, stored));
    }
    return spec.def;
}

function isRelevant(spec, resolved) {
    const when = spec?.when;
    if (!when)
        return true;
    const rules = Array.isArray(when) ? when : [when];
    return rules.every(rule => resolved?.[rule.key] === rule.value);
}

function sections(specs, defaultTitle = "") {
    if (!Array.isArray(specs) || specs.length === 0)
        return [];
    const groups = [];
    const byTitle = {};
    for (const spec of specs) {
        const title = spec?.section ?? defaultTitle;
        let group = byTitle[title];
        if (!group) {
            group = {
                "title": title,
                "specs": []
            };
            byTitle[title] = group;
            groups.push(group);
        }
        group.specs.push(spec);
    }
    return groups;
}
