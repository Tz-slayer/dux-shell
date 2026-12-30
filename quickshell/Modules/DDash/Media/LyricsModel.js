.pragma library

// A gap longer than breakGap seconds before a line, also before the first one, is an instrumental break.
function buildItems(lines, breakGap) {
    const items = [];
    let previousEnd = 0;
    for (let i = 0; i < lines.length; i++) {
        const line = lines[i];
        if (line.t - previousEnd > breakGap)
            items.push({
                kind: "break",
                line: i,
                t: previousEnd,
                e: line.t,
                move: line.move
            });
        items.push({
            kind: "line",
            line: i,
            t: line.t,
            e: line.e,
            move: line.move,
            group: line
        });
        if (Number.isFinite(line.e))
            previousEnd = Math.max(previousEnd, line.e);
    }
    return items;
}

function plainItems(lines) {
    return lines.map((text, i) => ({
                kind: "plain",
                line: i,
                text
            }));
}

// The break being played wins over the line before it, and the line moving in early wins over the break.
function centreItem(items, at, followIndex) {
    let low = 0;
    let high = items.length;
    while (low < high) {
        const mid = (low + high) >> 1;
        if (items[mid].t <= at)
            low = mid + 1;
        else
            high = mid;
    }
    let centre = low - 1;

    low = 0;
    high = items.length;
    while (low < high) {
        const mid = (low + high) >> 1;
        if (items[mid].line <= followIndex)
            low = mid + 1;
        else
            high = mid;
    }
    let followed = low - 1;
    if (followed >= 0 && items[followed].kind === "break")
        followed--;
    centre = Math.max(centre, followed);
    return Math.max(0, centre);
}

// Cues in text order, each with its character range and an end that never runs past the next cue.
function cueSpans(part) {
    const cues = part.w ?? [];
    const byTime = cues.map(cue => cue.t).sort((a, b) => a - b);
    const spans = [];
    let offset = 0;
    for (const cue of cues) {
        const next = byTime.find(t => t > cue.t) ?? Infinity;
        spans.push({
            start: offset,
            end: offset + cue.x.length,
            t: cue.t,
            e: Math.min(part.e, next, cue.e > cue.t ? cue.e : Infinity)
        });
        offset += cue.x.length;
    }
    return spans;
}

function toArray(list) {
    if (!list || typeof list.length !== "number" || list.length <= 0)
        return [];
    if (Array.isArray(list))
        return list;
    const out = [];
    for (let i = 0; i < list.length; i++)
        out.push(list[i]);
    return out;
}

// Character ranges of the rows the text wraps into. Text without spaces breaks between cues, and
// a token wider than a row breaks between characters.
function tokenRanges(text, spans, readings) {
    const tokens = [];
    if (/\s/.test(text.trim())) {
        const pattern = /\S+/g;
        let match;
        while ((match = pattern.exec(text)) !== null)
            tokens.push([match.index, match.index + match[0].length]);
        return tokens;
    }
    if (spans.length > 0) {
        for (const span of spans)
            tokens.push([span.start, span.end]);
        return tokens;
    }
    const readingList = toArray(readings);
    if (readingList.length > 0) {
        const sorted = readingList.slice().sort((a, b) => a.from - b.from);
        let pos = 0;
        for (const r of sorted) {
            const rf = Math.max(pos, Math.min(text.length, r.from));
            const rt = Math.max(rf, Math.min(text.length, r.to));
            if (rf > pos)
                tokens.push([pos, rf]);
            if (rt > rf)
                tokens.push([rf, rt]);
            pos = rt;
        }
        if (pos < text.length)
            tokens.push([pos, text.length]);
        if (tokens.length > 0)
            return tokens;
    }
    tokens.push([0, text.length]);
    return tokens;
}

function rowRubies(text, range, spans, readings, measure, rubyMeasure, defaultT) {
    const readingList = toArray(readings);
    if (readingList.length === 0 || typeof rubyMeasure !== "function")
        return [];
    const rubies = [];
    const sorted = readingList.slice().sort((a, b) => a.from - b.from);
    for (const r of sorted) {
        if (!r || typeof r.x !== "string" || !r.x)
            continue;
        const rf = Math.max(r.from, range.start);
        const rt = Math.min(r.to, range.end);
        if (rf >= rt)
            continue;
        const x0 = measure(text.slice(range.start, rf));
        const x1 = measure(text.slice(range.start, rt));
        const rw = rubyMeasure(r.x);
        const center = (x0 + x1) * 0.5;
        let t = defaultT;
        const rwWords = toArray(r.w);
        if (rwWords.length > 0 && Number.isFinite(rwWords[0].t)) {
            t = rwWords[0].t;
        } else {
            const span = spans.find(s => s.end > rf && s.start < rt);
            if (span && Number.isFinite(span.t))
                t = span.t;
        }
        let x = Math.round(center - rw * 0.5);
        if (rubies.length > 0) {
            const prev = rubies[rubies.length - 1];
            if (x < prev.x + prev.width + 2)
                x = Math.ceil(prev.x + prev.width + 2);
        }
        rubies.push({
            text: r.x,
            x,
            width: rw,
            t
        });
    }
    return rubies;
}

function layoutRows(text, spans, maxWidth, measure, readings, rubyMeasure, defaultT) {
    const tokens = tokenRanges(text, spans, readings);
    const rows = [];
    let row = null;
    for (const [start, end] of tokens) {
        if (row && measure(text.slice(row.start, end)) <= maxWidth) {
            row.end = end;
            continue;
        }
        if (row)
            rows.push(row);
        row = {
            start,
            end
        };
        while (row.end - row.start > 1 && measure(text.slice(row.start, row.end)) > maxWidth) {
            let cut = row.start + 1;
            while (cut + 1 < row.end && measure(text.slice(row.start, cut + 1)) <= maxWidth)
                cut++;
            rows.push({
                start: row.start,
                end: cut
            });
            row = {
                start: cut,
                end: row.end
            };
        }
    }
    if (row)
        rows.push(row);
    return rows.map(range => {
        const rowText = text.slice(range.start, range.end);
        return {
            text: rowText,
            width: measure(rowText),
            segments: rowSegments(text, range, spans, measure),
            rubies: rowRubies(text, range, spans, readings, measure, rubyMeasure, defaultT)
        };
    });
}

// The pixel stretch of each cue inside a row. A cue split over two rows splits its time in proportion.
function rowSegments(text, range, spans, measure) {
    const segments = [];
    for (const span of spans) {
        const from = Math.max(span.start, range.start);
        const to = Math.min(span.end, range.end);
        if (from >= to)
            continue;
        const length = Math.max(1, span.end - span.start);
        const duration = Number.isFinite(span.e) ? span.e - span.t : 0;
        segments.push({
            x0: measure(text.slice(range.start, from)),
            x1: measure(text.slice(range.start, to)),
            t: span.t + duration * (from - span.start) / length,
            e: span.t + duration * (to - span.start) / length
        });
    }
    return segments;
}

function partLayouts(parts, width, lead, background, gap, rubyMetrics) {
    let y = 0;
    const rubyMeasure = rubyMetrics ? text => rubyMetrics.advanceWidth(text) : null;
    return parts.map(part => {
        const metrics = part.background ? background : lead;
        const readings = !part.secondaryRole ? toArray(part.readings) : [];
        const rows = layoutRows(part.x || "\u00a0", cueSpans(part), width, text => metrics.advanceWidth(text), readings, rubyMeasure, part.t ?? 0);
        const hasRubies = rows.some(r => r.rubies && r.rubies.length > 0);
        const textHeight = Math.ceil(metrics.lineHeight);
        const rubyHeight = hasRubies && rubyMetrics ? Math.ceil(rubyMetrics.lineHeight + 2) : 0;
        const rowHeight = textHeight + rubyHeight;
        const layout = {
            part,
            rows,
            textHeight,
            rubyHeight,
            rowHeight,
            font: metrics.font,
            rubyFont: rubyMetrics ? rubyMetrics.font : metrics.font,
            y
        };
        y += rows.length * rowHeight + gap;
        return layout;
    });
}

function layoutsHeight(layouts, gap) {
    return layouts.reduce((sum, layout) => sum + layout.rows.length * layout.rowHeight, 0) + Math.max(0, layouts.length - 1) * gap;
}

function rowHeight(item, layouts, breakSize, padding, gap) {
    return (item.kind === "break" ? breakSize : layoutsHeight(layouts, gap)) + padding * 2;
}

// Where the fill's edge sits: each started cue sweeps across its own span over its own time, and
// without the sweep it fills at once. The soft lead runs ahead of the edge, so the row's first cue
// starts a lead's width before its glyphs and nothing is lit before it begins.
function fillEdge(segments, at, sweep, lead) {
    let edge = -lead;
    for (const segment of segments) {
        if (segment.t > at)
            continue;
        const progress = sweep && segment.e > segment.t ? Math.min(1, (at - segment.t) / (segment.e - segment.t)) : 1;
        const from = segment.x0 > 0 ? segment.x0 : -lead;
        edge = Math.max(edge, from + (segment.x1 - from) * progress);
    }
    return edge;
}

// The timing edge jumps across a word sung in a few frames and snaps to the end of one cut short.
// Averaging it over a window centred on the clock turns every jump into a glide of the window's
// length that starts half a window early, since the cue times are known ahead.
function smoothEdge(segments, at, lead, window) {
    const taps = 7;
    let edge = 0;
    let total = 0;
    for (let i = 0; i < taps; i++) {
        const weight = Math.min(i + 1, taps - i);
        edge += weight * fillEdge(segments, at + window * (i / (taps - 1) - 0.5), true, lead);
        total += weight;
    }
    return edge / total;
}

// The first strong character decides, so digits and punctuation do not count.
function isRtl(text) {
    for (let i = 0; i < text.length; i++) {
        const code = text.charCodeAt(i);
        if ((code >= 0x0590 && code <= 0x08FF) || (code >= 0xFB1D && code <= 0xFDFF) || (code >= 0xFE70 && code <= 0xFEFF))
            return true;
        if ((code >= 0x41 && code <= 0x5A) || (code >= 0x61 && code <= 0x7A) || (code >= 0xC0 && code <= 0x58F) || (code >= 0x900 && code <= 0x1FFF) || (code >= 0x2E80 && code <= 0xA4CF) || (code >= 0xAC00 && code <= 0xD7AF))
            return false;
    }
    return false;
}
