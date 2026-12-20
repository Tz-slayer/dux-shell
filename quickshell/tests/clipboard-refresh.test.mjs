import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";
import test from "node:test";

const source = readFileSync(new URL("../Services/ClipboardService.qml", import.meta.url), "utf8");

function clipboard() {
    const requests = [];
    const deferred = new Set();
    const context = vm.createContext({
        clipboardAvailable: true, refCount: 0, _pasteSupportChecked: false,
        searchText: "", activeFilter: "all", activeTab: "recents", pageSize: 100,
        selectedIndex: 0, keyboardNavigationActive: false,
        unpinnedEntries: [], unpinnedTotal: 0, allPinnedEntries: [], pinnedEntries: [],
        _unpinnedSeq: 0, _pinnedSeq: 0, _allPinnedSeq: 0,
        _fetchFromTop: false, _fetchPinned: false, _loadingMore: false,
        Qt: { callLater: fn => deferred.add(fn) },
        DMSService: {
            isConnected: true,
            sendRequest: (method, params, callback) => requests.push({ method, params, callback })
        },
        log: { warn() {} }
    });
    context.root = context;
    Object.defineProperty(context, "filterActive", { get: () => context.searchText.trim() !== "" || context.activeFilter !== "all" });
    const methods = ["refreshPasteSupport", "refresh", "queueFetch", "fetchEntries", "fetchAllPinned", "entryQuery", "applyEntries", "clampSelection", "reset"];
    for (const name of methods) {
        const match = source.match(new RegExp(`^    function ${name}\\([^)]*\\) \\{\\n[\\s\\S]*?^    \\}`, "m"));
        assert.ok(match, name);
        vm.runInContext(match[0], context);
    }
    for (const name of ["onRefCountChanged", "onClipboardAvailableChanged"]) {
        const match = source.match(new RegExp(`^    ${name}: \\{\\n([\\s\\S]*?)^    \\}`, "m"));
        assert.ok(match, name);
        vm.runInContext(`function ${name}() {${match[1]}}`, context);
    }
    return {
        service: context, requests,
        activate() { context.refCount = 1; context.onRefCountChanged(); },
        flush() { const calls = [...deferred]; deferred.clear(); calls.forEach(fn => fn()); },
        searches() { return requests.filter(req => req.method === "clipboard.search" && !req.params.pinned); }
    };
}

const entry = { id: 19, preview: "copied text", size: 11, mimeType: "text/plain" };
function reply(request, entries = [entry]) {
    request.callback({ result: { entries, total: entries.length } });
}

test("activation loads history after a reset before the deferred reference is acquired", () => {
    const h = clipboard();
    h.service.reset();
    h.activate();
    h.flush();
    assert.equal(h.searches().length, 1);
    reply(h.searches()[0]);
    assert.equal(h.service.unpinnedEntries[0].id, entry.id);
});

test("closing and reopening preserves loaded rows until the new query completes", () => {
    const h = clipboard();
    h.service.unpinnedEntries = [entry];
    h.service.unpinnedTotal = 1;
    h.service.allPinnedEntries = [{ ...entry, id: 20 }];
    h.service.pinnedEntries = h.service.allPinnedEntries;
    h.service.reset();
    assert.equal(h.service.unpinnedEntries.length, 1);
    assert.equal(h.service.unpinnedTotal, 1);
    assert.equal(h.service.pinnedEntries.length, 1);
    h.activate();
    h.flush();
    reply(h.searches()[0], []);
    assert.equal(h.service.unpinnedEntries.length, 0, "an authoritative empty result still clears the list");
    assert.equal(h.service.unpinnedTotal, 0);
});

test("a reset and reopen discards the previous query's late response", () => {
    const h = clipboard();
    h.service.refresh();
    h.flush();
    const old = h.searches()[0];
    h.service.reset();
    h.activate();
    h.flush();
    reply(h.searches().at(-1));
    reply(old, []);
    assert.equal(h.service.unpinnedEntries[0].id, entry.id);
});

test("an open clipboard loads when the backend connects and coalesces repeated refreshes", () => {
    const h = clipboard();
    h.service.clipboardAvailable = false;
    h.activate();
    h.flush();
    assert.equal(h.searches().length, 0);
    h.service.clipboardAvailable = true;
    h.service.onClipboardAvailableChanged();
    h.service.refresh();
    h.service.refresh();
    h.flush();
    assert.equal(h.searches().length, 1);
    reply(h.searches()[0]);
    assert.equal(h.service.unpinnedEntries.length, 1);
    h.flush();
    assert.equal(h.searches().length, 1, "no refresh loop while idle");
});
