pragma Singleton
pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Quickshell.Io
import qs.Common
import qs.Services

// Shared coordinator for built-in Wallpaper Glow: deduplicates C++ glow mask analysis
// across screens, shares one AudioAnalysisSubscription, and gates shader time updates.
Singleton {
    id: root

    readonly property var log: Log.scoped("WallpaperGlowService")

    property int _visibleConsumers: 0
    property int _readyConsumers: 0
    property var _maskCache: ({})
    property var _inFlight: ({})
    property var _errorKeys: ({})
    property int cacheRevision: 0

    readonly property bool glowEnabled: SettingsData.wallpaperGlowEnabled
    readonly property string mode: SettingsData.wallpaperGlowMode || "bands"
    readonly property real strength: Math.max(10, Math.min(300, SettingsData.wallpaperGlowStrength)) / 100
    readonly property real bloom: Math.max(0, Math.min(300, SettingsData.wallpaperGlowBloom)) / 100
    readonly property int threshold: Math.max(0, Math.min(100, SettingsData.wallpaperGlowThreshold))
    readonly property string colorChoice: SettingsData.wallpaperGlowColor || "image"
    readonly property string colorsMode: SettingsData.wallpaperGlowColors || "hue"
    readonly property string idleMode: SettingsData.wallpaperGlowIdle || "off"
    readonly property real speed: Math.max(10, Math.min(300, SettingsData.wallpaperGlowSpeed)) / 100 * 0.45
    readonly property int fps: Math.max(10, Math.min(60, SettingsData.wallpaperGlowFps))
    readonly property int sensitivity: Math.max(10, Math.min(300, SettingsData.wallpaperGlowSensitivity))

    readonly property bool inOverview: CompositorService.isNiri && NiriService.inOverview
    readonly property bool playing: MprisController.activePlayer?.isPlaying ?? false
    readonly property bool audioActive: glowEnabled && _readyConsumers > 0 && playing && !inOverview

    readonly property var bands: audioActive ? audioSub.bands16 : _zeroBands
    readonly property real level: audioActive ? audioSub.level : 0
    readonly property bool audioRunning: audioSub.running
    readonly property var _zeroBands: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]

    readonly property real _startMs: Date.now()
    property real shaderTime: 0
    property vector4d beatTime: Qt.vector4d(-100, -100, -100, -100)
    property vector4d beatStrength: Qt.vector4d(0, 0, 0, 0)
    property real _lastBeatClock: -100
    property real breath: 0

    readonly property real idleValue: {
        if (audioRunning)
            return 0;
        if (idleMode === "glow")
            return 0.18;
        if (idleMode === "breathe")
            return breath;
        return 0;
    }

    readonly property bool _needsShaderTime: (mode === "flow" || mode === "sparkle")
        && (audioRunning || (mode === "flow" && (shaderTime - _lastBeatClock) >= 0 && (shaderTime - _lastBeatClock) <= 6.0))

    function nowSec() {
        return ((Date.now() - _startMs) / 1000) % 3600;
    }

    function addVisibleConsumer(delta) {
        _visibleConsumers = Math.max(0, _visibleConsumers + delta);
    }

    function addReadyConsumer(delta) {
        _readyConsumers = Math.max(0, _readyConsumers + delta);
    }

    function maskKeyFor(imagePath) {
        if (!imagePath || imagePath.startsWith("#"))
            return "";
        return imagePath + "|" + threshold + "|" + colorsMode;
    }

    function maskFor(imagePath) {
        void cacheRevision;
        const key = maskKeyFor(imagePath);
        return key ? (_maskCache[key] ?? null) : null;
    }

    function requestMask(imagePath) {
        if (!glowEnabled || !imagePath || imagePath.startsWith("#"))
            return;
        const key = maskKeyFor(imagePath);
        if (!key || _maskCache[key] || _inFlight[key])
            return;

        const nextFlight = Object.assign({}, _inFlight);
        nextFlight[key] = true;
        _inFlight = nextFlight;

        DMSService.sendRequest("wallpaper.glowMask", {
            "image": imagePath,
            "threshold": threshold,
            "colors": colorsMode
        }, response => {
            const cleaned = Object.assign({}, _inFlight);
            delete cleaned[key];
            _inFlight = cleaned;

            if (response?.error) {
                if (!_errorKeys[key]) {
                    const nextErr = Object.assign({}, _errorKeys);
                    nextErr[key] = true;
                    _errorKeys = nextErr;
                    log.warn("wallpaper.glowMask failed:", response.error);
                }
                return;
            }
            const res = response?.result;
            if (!res || !res.core)
                return;

            const nextCache = Object.assign({}, _maskCache);
            const keys = Object.keys(nextCache);
            if (keys.length >= 16)
                delete nextCache[keys[0]];
            nextCache[key] = res;
            _maskCache = nextCache;
            cacheRevision++;
        });
    }

    readonly property AudioAnalysisSubscription audioSub: AudioAnalysisSubscription {
        active: root.audioActive
        probeWhenInactive: root.glowEnabled
        bands: 16
        fps: root.fps
        sensitivity: root.sensitivity
        needLevels: true

        onFrame: {
            if (!root._needsShaderTime)
                return;
            const hasEnergy = root.level > 0.004 || root.mode === "flow";
            if (hasEnergy)
                root.shaderTime = root.nowSec();
        }

        onBeat: strength => {
            const now = root.nowSec();
            const times = [root.beatTime.x, root.beatTime.y, root.beatTime.z, root.beatTime.w];
            const strengths = [root.beatStrength.x, root.beatStrength.y, root.beatStrength.z, root.beatStrength.w];
            let oldest = 0;
            for (let i = 1; i < 4; i++) {
                if (times[i] < times[oldest])
                    oldest = i;
            }
            times[oldest] = now;
            strengths[oldest] = strength;
            root.beatTime = Qt.vector4d(times[0], times[1], times[2], times[3]);
            root.beatStrength = Qt.vector4d(strengths[0], strengths[1], strengths[2], strengths[3]);
            root._lastBeatClock = now;
            if (root.mode === "flow")
                root.shaderTime = now;
        }
    }

    // Keeps flow decay advancing cleanly even if audio goes silent right after a beat.
    Timer {
        interval: 33
        repeat: true
        running: root.glowEnabled && !root.audioRunning && root.mode === "flow" && !root.inOverview && root._visibleConsumers > 0 && (root.shaderTime - root._lastBeatClock) >= 0 && (root.shaderTime - root._lastBeatClock) <= 6.0
        onTriggered: root.shaderTime = root.nowSec()
    }

    Timer {
        interval: 66
        repeat: true
        running: root.glowEnabled && !root.audioRunning && root.idleMode === "breathe" && !root.inOverview && root._visibleConsumers > 0
        onTriggered: {
            const t = root.nowSec();
            root.breath = 0.04 + 0.2 * Math.pow(0.5 + 0.5 * Math.sin(t * 2 * Math.PI / 5.5), 2);
        }
    }

    IpcHandler {
        target: "wallpaperGlow"

        function toggle(): string {
            const next = !SettingsData.wallpaperGlowEnabled;
            SettingsData.set("wallpaperGlowEnabled", next);
            return next ? "Wallpaper glow enabled" : "Wallpaper glow disabled";
        }

        function on(): string {
            SettingsData.set("wallpaperGlowEnabled", true);
            return "Wallpaper glow enabled";
        }

        function off(): string {
            SettingsData.set("wallpaperGlowEnabled", false);
            return "Wallpaper glow disabled";
        }

        function mode(m: string): string {
            const allowed = ["sync", "bands", "flow", "sparkle", "spectrum"];
            if (allowed.indexOf(m) < 0)
                return "unknown mode; allowed: " + allowed.join(", ");
            SettingsData.set("wallpaperGlowMode", m);
            return "mode " + m;
        }
    }
}
