import assert from "node:assert/strict";
import test from "node:test";
import { loadScript } from "./qml-script.mjs";

const badges = loadScript(new URL("../Common/NotificationBadges.js", import.meta.url));

const groupKey = w => (w.desktopEntry && w.desktopEntry !== "" ? w.desktopEntry : w.appName).toLowerCase();

test("normalizeKey preserves .desktop RDNS appIds while stripping desktop file suffixes", () => {
    assert.equal(badges.normalizeKey("Org.Telegram.Desktop"), "org.telegram.desktop");
    assert.equal(badges.normalizeKey("Org.Telegram.Desktop.desktop"), "org.telegram.desktop");
    assert.equal(badges.normalizeKey("firefox.desktop"), "firefox");
    assert.equal(badges.normalizeKey("  discord  "), "discord");
    assert.equal(badges.normalizeKey(""), "");
});

test("buildUnreadCounts mirrors NotificationService seenNotifications semantics", () => {
    const n1 = { notification: {}, desktopEntry: "org.telegram.desktop.desktop", appName: "Telegram" };
    const n2 = { notification: {}, desktopEntry: "", appName: "Discord" };
    const n3 = { notification: {}, desktopEntry: "org.telegram.desktop", appName: "Telegram" };

    const initial = badges.buildUnreadCounts([n1, n2], [], groupKey);
    assert.equal(initial["org.telegram.desktop"], 1);
    assert.equal(initial["discord"], 1);

    // markNotificationsSeen() snapshots [n1, n2]; both become 0.
    const afterSeen = badges.buildUnreadCounts([n1, n2], [n1, n2], groupKey);
    assert.equal(afterSeen["org.telegram.desktop"], undefined);
    assert.equal(afterSeen["discord"], undefined);

    // New arrival n3 is unseen while n1/n2 remain seen.
    const withNew = badges.buildUnreadCounts([n1, n2, n3], [n1, n2], groupKey);
    assert.equal(withNew["org.telegram.desktop"], 1);
    assert.equal(withNew["discord"], undefined);
});

test("PWA desktopEntry does not bleed into browser appName bucket", () => {
    const pwa = { notification: {}, desktopEntry: "chrome-whatsapp-Default", appName: "Google Chrome" };
    const counts = badges.buildUnreadCounts([pwa], [], groupKey);

    assert.equal(badges.unreadCountForCandidates(counts, ["google-chrome", "Google Chrome"]), 0);
    assert.equal(badges.unreadCountForCandidates(counts, ["chrome-whatsapp-Default", "WhatsApp"]), 1);
});

test("unreadCountForCandidates checks priority order without double-counting", () => {
    const n1 = { notification: {}, desktopEntry: "telegram-desktop", appName: "Telegram" };
    const counts = badges.buildUnreadCounts([n1], [], groupKey, id => (id === "telegram-desktop" ? "org.telegram.desktop" : ""));

    assert.equal(badges.unreadCountForCandidates(counts, ["org.telegram.desktop", "Telegram"]), 1);
});
