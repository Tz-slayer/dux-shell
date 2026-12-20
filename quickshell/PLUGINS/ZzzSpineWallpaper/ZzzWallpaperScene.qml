pragma ComponentBehavior: Bound

import QtQuick
import Quickshell.Io
import Dux.Spine 1.0
import qs.Common
import qs.Modules.Plugins
import qs.Services
import "./ScenePack.js" as ScenePack

WallpaperPluginComponent {
    id: root

    contentReady: true
    interactive: true
    overviewBackdropPath: packPath ? (packPath + "/backgrounds/kv_bg.jpg") : ""
    paletteSourcePath: _resolvedPosterPath
    paletteSeedColor: "#2e487a"
    paletteSourcePending: _posterPending
    stackLayers: [
        { id: "foreground", title: I18n.tr("Chessboard & Foreground"), defaultRole: "front" },
        { id: "characters", title: I18n.tr("Characters"), defaultRole: "front" }
    ]
    foregroundSliceComponent: sliceViewComponent

    readonly property string defaultPackPath: "/home/tz/Downloads/github/zzz-wallpaper-assets"
    property string packPath: defaultPackPath
    property int fpsLimit: 60
    property bool parallaxEnabled: true
    property real parallaxStrength: 1.0
    property bool rippleEnabled: true
    property real rippleStrength: 1.0
    property bool showMask: true
    property bool audioOnlyWhilePlaying: false
    property real audioPillarSensitivity: 1.2
    property bool bannerStarEnabled: true
    property string bannerStarMode: "bands"
    property string bannerStarColor: "image"
    property real bannerStarIntensity: 1.0
    property real bannerStarBloom: 1.0
    property string bannerStarIdle: "off"

    property real targetPointerX: 0.0
    property real targetPointerY: 0.0
    property real smoothPointerX: 0.0
    property real smoothPointerY: 0.0

    property bool rippleActive: false
    property real rippleProgress: 0.0
    property real rippleOriginU: 0.45
    property real rippleOriginV: 0.50

    readonly property real _clockStartMs: Date.now()
    property real _audioTimeSec: 0.0
    property real _audioBeatBoost: 0.0
    property real _audioLevelSmooth: 0.0
    property real _audioStarLow: 0.0
    property real _audioStarMid: 0.0
    property real _audioStarHigh: 0.0
    property vector4d _beatTimes: Qt.vector4d(-100, -100, -100, -100)
    property vector4d _beatStrengths: Qt.vector4d(0, 0, 0, 0)
    property real _lastBeatClock: -100.0
    property real _starBreath: 0.0
    readonly property bool _audioMediaPlaying: !root.audioOnlyWhilePlaying || (MprisController.activePlayer?.isPlaying ?? false)
    readonly property bool _anyAudioEnabled: root.bannerStarEnabled
    readonly property bool _audioSubActive: root.playing && root._anyAudioEnabled && root._audioMediaPlaying
    readonly property bool _starFlowTailActive: root.bannerStarEnabled && root.bannerStarMode === "flow" && (root._audioTimeSec - root._lastBeatClock) >= 0.0 && (root._audioTimeSec - root._lastBeatClock) <= 4.0
    readonly property bool _hasAlbumAccent: MprisController.activePlayer !== null && TrackArtService.resolvedArtUrl !== "" && MediaAccentService._accent !== null
    readonly property color _targetStarColor: {
        if (root.bannerStarColor === "album" && root._hasAlbumAccent)
            return MediaAccentService._accent;
        if (root.bannerStarColor === "accent")
            return Theme.primary;
        return Qt.rgba(0.20, 0.76, 1.0, 1.0);
    }
    property color _activeStarColor: root._targetStarColor
    Behavior on _activeStarColor {
        enabled: root.playing && root.bannerStarEnabled && !Theme.reduceMotion
        ColorAnimation {
            duration: Theme.motionMs(600)
            easing.type: Easing.InOutCubic
        }
    }
    on_ActiveStarColorChanged: {
        if (root.playing && root.bannerStarEnabled && sceneView.ready)
            root.syncEffects();
    }

    property string _loadedPackPath: ""
    property bool _loadedShowMask: true
    property string _cachedSceneJson: ""
    property var _bandSceneLayerIds: ({ characters: [], foreground: [] })
    property var _allSceneLayerIds: []

    readonly property string _posterCacheDir: Paths.strip(Paths.cache) + "/wallpaper-plugins/zzzSpineWallpaper"
    readonly property string _posterKey: root.packPath ? (root.packPath + "|" + (root.showMask ? "1" : "0")) : ""
    readonly property string _posterPath: _posterKey ? `${_posterCacheDir}/${Qt.md5(_posterKey)}.jpg` : ""
    property string _resolvedPosterPath: ""
    property bool _posterPending: false
    property bool _needsPosterCapture: false
    property bool _posterGrabBusy: false
    readonly property bool _posterCaptureReady: _needsPosterCapture && sceneView.ready && root._allSceneLayerIds.length > 0 && width > 0 && height > 0 && (Window.window?.visible ?? false) && posterCaptureLoader.item !== null && posterCaptureLoader.item.width > 0 && posterCaptureLoader.item.height > 0

    on_PosterPathChanged: _syncPosterCache()
    on_PosterCaptureReadyChanged: {
        if (_posterCaptureReady)
            posterGrabTimer.restart();
    }

    function _syncPosterCache() {
        const expectedPath = root._posterPath;
        root._resolvedPosterPath = "";
        root._posterGrabBusy = false;
        posterGrabTimer.stop();
        if (!expectedPath || !root.packPath) {
            root._posterPending = false;
            root._needsPosterCapture = false;
            return;
        }
        root._posterPending = true;
        root._needsPosterCapture = false;
        const cmdId = "zzzPosterCheck:" + (root.screenName || "default");
        const sceneJsonPath = root.packPath + "/scene/wallpaper-scene.json";
        Proc.runCommand(cmdId, ["sh", "-c", "mkdir -p \"${1%/*}\" && [ -s \"$1\" ] && [ \"$1\" -nt \"$2\" ]", "sh", expectedPath, sceneJsonPath], (_, exitCode) => {
            if (root._posterPath !== expectedPath)
                return;
            if (exitCode === 0) {
                root._resolvedPosterPath = expectedPath;
                root._posterPending = false;
                root._needsPosterCapture = false;
            } else {
                root._needsPosterCapture = true;
                if (root._posterCaptureReady)
                    posterGrabTimer.restart();
            }
        });
    }

    function _capturePosterFrame() {
        if (!root._posterCaptureReady || root._posterGrabBusy)
            return;
        const expectedPath = root._posterPath;
        const sourceItem = posterCaptureLoader.item;
        if (!expectedPath || !sourceItem)
            return;
        const grabW = 640;
        const grabH = Math.max(360, Math.round(grabW * root.height / Math.max(1, root.width)));
        const safeScreen = (root.screenName || "default").replace(/[^a-zA-Z0-9_-]/g, "_");
        const partPath = expectedPath + ".part." + safeScreen + ".jpg";
        root._posterGrabBusy = true;

        const started = sourceItem.grabToImage(result => {
            if (root._posterPath !== expectedPath) {
                root._posterGrabBusy = false;
                return;
            }
            if (!result || !result.saveToFile(partPath)) {
                root._posterGrabBusy = false;
                root._needsPosterCapture = false;
                root._posterPending = false;
                return;
            }
            const mvId = "zzzPosterCommit:" + (root.screenName || "default");
            Proc.runCommand(mvId, ["mv", "-f", partPath, expectedPath], (_, exitCode) => {
                if (root._posterPath !== expectedPath) {
                    root._posterGrabBusy = false;
                    return;
                }
                root._posterGrabBusy = false;
                root._needsPosterCapture = false;
                if (exitCode === 0)
                    root._resolvedPosterPath = expectedPath;
                root._posterPending = false;
            });
        }, Qt.size(grabW, grabH));

        if (!started) {
            root._posterGrabBusy = false;
            root._needsPosterCapture = false;
            root._posterPending = false;
        }
    }

    function _sceneIdsForBands(bandIds) {
        if (!bandIds || !bandIds.length)
            return [];
        const out = [];
        const map = root._bandSceneLayerIds || {};
        for (let i = 0; i < bandIds.length; ++i) {
            const ids = map[bandIds[i]];
            if (ids && ids.length) {
                for (let j = 0; j < ids.length; ++j)
                    out.push(ids[j]);
            }
        }
        return out;
    }

    Behavior on smoothPointerX {
        enabled: root.playing && root.parallaxEnabled
        NumberAnimation {
            duration: 160
            easing.type: Easing.OutCubic
        }
    }

    Behavior on smoothPointerY {
        enabled: root.playing && root.parallaxEnabled
        NumberAnimation {
            duration: 160
            easing.type: Easing.OutCubic
        }
    }

    onSmoothPointerXChanged: syncEffects()
    onSmoothPointerYChanged: syncEffects()
    onRippleProgressChanged: syncEffects()
    onRippleActiveChanged: syncEffects()
    onRippleStrengthChanged: syncEffects()

    onParallaxEnabledChanged: {
        if (!parallaxEnabled) {
            targetPointerX = 0.0;
            targetPointerY = 0.0;
            smoothPointerX = 0.0;
            smoothPointerY = 0.0;
        }
    }

    function updateOverviewState(inOverview, blurActive) {
        if (inOverview) {
            // Pause on the exact current frame like VideoWallpaperSource instead of snapping parallax away.
            if (rippleAnim.running)
                rippleAnim.stop();
        }
        invalidate();
    }

    onPlayingChanged: {
        if (!playing) {
            if (rippleAnim.running)
                rippleAnim.stop();
            rippleActive = false;
        }
    }

    onPluginDataChanged: loadSettings()

    function loadSettings() {
        if (!root.pluginService || !root.pluginId)
            return;

        const nextPack = String(root.getData("packPath", root.defaultPackPath) || root.defaultPackPath).trim();
        root.packPath = nextPack || root.defaultPackPath;
        root.fpsLimit = Math.max(15, Math.min(120, Number(root.getData("fpsLimit", 60)) || 60));
        root.parallaxEnabled = Boolean(root.getData("parallaxEnabled", true));
        root.parallaxStrength = Math.max(0.0, Math.min(2.0, Number(root.getData("parallaxStrength", 100)) / 100.0));
        root.rippleEnabled = Boolean(root.getData("rippleEnabled", true));
        root.rippleStrength = Math.max(0.0, Math.min(2.0, Number(root.getData("rippleStrength", 100)) / 100.0));
        root.showMask = Boolean(root.getData("showMask", true));
        root.audioOnlyWhilePlaying = Boolean(root.getData("audioOnlyWhilePlaying", false));
        root.audioPillarSensitivity = Math.max(0.2, Math.min(3.0, Number(root.getData("audioPillarSensitivity", 120)) / 100.0));
        root.bannerStarEnabled = Boolean(root.getData("bannerStarEnabled", true));
        const modeVal = String(root.getData("bannerStarMode", "bands") || "bands");
        root.bannerStarMode = ["sync", "bands", "flow", "sparkle"].indexOf(modeVal) >= 0 ? modeVal : "bands";
        const colorVal = String(root.getData("bannerStarColor", "image") || "image");
        root.bannerStarColor = ["image", "album", "accent"].indexOf(colorVal) >= 0 ? colorVal : "image";
        root.bannerStarIntensity = Math.max(0.1, Math.min(2.0, Number(root.getData("bannerStarIntensity", 100)) / 100.0));
        root.bannerStarBloom = Math.max(0.0, Math.min(2.5, Number(root.getData("bannerStarBloom", 100)) / 100.0));
        const idleVal = String(root.getData("bannerStarIdle", "off") || "off");
        root.bannerStarIdle = ["off", "glow", "breathe"].indexOf(idleVal) >= 0 ? idleVal : "off";
        if (root.bannerStarIdle !== "breathe")
            root._starBreath = 0.0;

        if (!root._anyAudioEnabled)
            _resetAudioState();

        if (root.packPath !== root._loadedPackPath) {
            root._cachedSceneJson = "";
            sceneFile.path = root.packPath + "/scene/wallpaper-scene.json";
        } else if (root.showMask !== root._loadedShowMask && root._cachedSceneJson) {
            applySceneJson(root._cachedSceneJson);
        }
        syncEffects();
    }

    function _nowSec() {
        return ((Date.now() - root._clockStartMs) / 1000.0) % 3600.0;
    }

    function _resetAudioState() {
        root._audioBeatBoost = 0.0;
        root._audioLevelSmooth = 0.0;
        root._audioStarLow = 0.0;
        root._audioStarMid = 0.0;
        root._audioStarHigh = 0.0;
        root._beatTimes = Qt.vector4d(-100, -100, -100, -100);
        root._beatStrengths = Qt.vector4d(0, 0, 0, 0);
        root._lastBeatClock = -100.0;
    }

    function _stepAudioDecay(factor) {
        root._audioTimeSec = root._nowSec();
        root._audioBeatBoost = root._audioBeatBoost * factor < 0.002 ? 0.0 : root._audioBeatBoost * factor;
        root._audioLevelSmooth = root._audioLevelSmooth * factor < 0.002 ? 0.0 : root._audioLevelSmooth * factor;
        root._audioStarLow = root._audioStarLow * factor < 0.002 ? 0.0 : root._audioStarLow * factor;
        root._audioStarMid = root._audioStarMid * factor < 0.002 ? 0.0 : root._audioStarMid * factor;
        root._audioStarHigh = root._audioStarHigh * factor < 0.002 ? 0.0 : root._audioStarHigh * factor;
        root.syncEffects();
    }

    function _resampleNormalizedBands(src16, targetCount, overallLevel) {
        const out = [];
        const srcLen = src16 ? src16.length : 0;
        if (srcLen === 0)
            return out;
        const n = Math.max(1, targetCount);
        const ratio = srcLen / n;
        const levelVal = Math.max(0.0, Number(overallLevel) || 0.0);
        const levelLift = Math.min(0.32, levelVal * 0.28);
        const gain = 0.78 + 0.58 * root.audioPillarSensitivity;
        let hasSignal = levelVal > 0.015;
        if (!hasSignal) {
            for (let k = 0; k < srcLen; ++k) {
                if ((Number(src16[k]) || 0.0) > 0.01) {
                    hasSignal = true;
                    break;
                }
            }
        }
        if (!hasSignal)
            return out;
        for (let i = 0; i < n; ++i) {
            const start = Math.floor(i * ratio);
            const end = Math.max(start + 1, Math.min(srcLen, Math.ceil((i + 1) * ratio)));
            let peakBand = 0.0;
            let sumBand = 0.0;
            for (let j = start; j < end; ++j) {
                const v = Math.max(0.0, Number(src16[j]) || 0.0);
                sumBand += v;
                if (v > peakBand)
                    peakBand = v;
            }
            const avgBand = sumBand / (end - start);
            const combined = avgBand * 0.62 + peakBand * 0.38;
            const withFloor = Math.max(combined, levelLift * 0.52);
            const shaped = Math.min(1.45, (Math.pow(withFloor, 0.70) + levelLift * 0.25) * gain);
            out.push(shaped);
        }
        return out;
    }

    function _smoothStarBand(prev, target) {
        const clamped = Math.max(0.0, Math.min(1.5, Number(target) || 0.0));
        const alpha = clamped >= prev ? 0.68 : 0.24;
        const val = prev + (clamped - prev) * alpha;
        return val < 0.002 ? 0.0 : val;
    }

    function _fractHash(n) {
        const s = Math.sin(n * 12.9898) * 43758.5453;
        return s - Math.floor(s);
    }

    function _starDriveAt(idx, starDist, starPhase, bandVal, nowSec, idleDrive) {
        let drive = 0.0;
        if (root.bannerStarMode === "sync") {
            drive = root._audioLevelSmooth * 1.20 + root._audioBeatBoost * 0.35;
        } else if (root.bannerStarMode === "flow") {
            const width = 0.22;
            const speed = 0.65;
            const times = [root._beatTimes.x, root._beatTimes.y, root._beatTimes.z, root._beatTimes.w];
            const strengths = [root._beatStrengths.x, root._beatStrengths.y, root._beatStrengths.z, root._beatStrengths.w];
            for (let k = 0; k < 4; ++k) {
                const dtBeat = nowSec - times[k];
                if (dtBeat < 0.0 || dtBeat > 4.0)
                    continue;
                const front = dtBeat * speed;
                const d = (starDist - front) / width;
                const trail = d < 0.0 ? Math.exp(d * 0.45) : Math.exp(-d * d);
                drive += strengths[k] * trail * Math.exp(-dtBeat * 1.05) * 1.35;
            }
            drive += root._audioLevelSmooth * 0.30;
        } else if (root.bannerStarMode === "sparkle") {
            const rate = 5.0 + starPhase * 9.0;
            const z = nowSec * rate + starPhase * 97.0;
            const fz = Math.floor(z);
            const t = z - fz;
            const sm = t * t * (3.0 - 2.0 * t);
            const a = root._fractHash(fz + starPhase * 311.0);
            const b = root._fractHash(fz + 1.0 + starPhase * 311.0);
            const flicker = a + (b - a) * sm;
            const push = bandVal * 1.25 + root._audioLevelSmooth * 0.35;
            drive = push * (0.25 + 0.95 * flicker * flicker);
        } else {
            const beatShare = idx === 0 ? 0.62 : (idx === 1 ? 0.28 : 0.18);
            drive = bandVal * (0.95 + idx * 0.10) + root._audioBeatBoost * beatShare;
        }
        return Math.max(0.0, Math.min(2.4, drive + idleDrive));
    }

    function _tieredStarColor(baseColor, tierIndex) {
        const scales = [1.0, 0.80, 0.64];
        const rawS = baseColor.hsvSaturation;
        const baseS = rawS < 0.08 ? rawS : Math.min(1.0, Math.max(0.84, rawS * 1.20));
        const hue = Math.max(0.0, baseColor.hsvHue);
        const sat = Math.min(1.0, baseS * scales[tierIndex]);
        return Qt.hsva(hue, sat, 1.0, 1.0);
    }

    function _starSlotEffect(drive, minGlow, tintColor, gain, coreBoost) {
        const rawE = Math.max(0.0, Math.min(2.4, drive)) * root.bannerStarIntensity;
        const e = Math.max(minGlow, rawE);
        const mult = 1.0 + rawE * coreBoost;
        return {
            r: mult,
            g: mult,
            b: mult,
            a: 1.0,
            glowR: e * Math.max(0.01, tintColor.r) * gain,
            glowG: e * Math.max(0.01, tintColor.g) * gain,
            glowB: e * Math.max(0.01, tintColor.b) * gain
        };
    }

    function _advanceAudioFrame() {
        if (!root.playing || !root._anyAudioEnabled)
            return;
        root._audioTimeSec = root._nowSec();
        root._audioBeatBoost = Math.max(0.0, root._audioBeatBoost * 0.86);

        const src16 = (audioSub.bands16 && audioSub.bands16.length >= 16) ? audioSub.bands16 : (audioSub.spectrum || []);
        const gain = 0.78 + 0.58 * root.audioPillarSensitivity;
        const levelTarget = audioSub.silent ? 0.0 : Math.min(1.45, Math.pow(Math.max(0.0, Number(audioSub.level) || 0.0), 0.72) * gain);
        root._audioLevelSmooth = _smoothStarBand(root._audioLevelSmooth, levelTarget);
        const starTargets = (!audioSub.silent && root.bannerStarEnabled)
            ? root._resampleNormalizedBands(src16, 3, audioSub.level)
            : [];
        root._audioStarLow = _smoothStarBand(root._audioStarLow, starTargets[0]);
        root._audioStarMid = _smoothStarBand(root._audioStarMid, starTargets[1]);
        root._audioStarHigh = _smoothStarBand(root._audioStarHigh, starTargets[2]);
        root.syncEffects();
    }

    function applySceneJson(jsonText) {
        if (!jsonText)
            return;
        try {
            const cfg = ScenePack.buildSceneConfig(jsonText, root.packPath, {
                stage: "full",
                includeMask: root.showMask
            });

            sceneView.designSize = Qt.size(cfg.designWidth, cfg.designHeight);
            sceneView.fov = cfg.fov;
            sceneView.cameraPosition = Qt.vector3d(cfg.cameraPosition[0], cfg.cameraPosition[1], cfg.cameraPosition[2]);
            sceneView.layers = cfg.layers;
            const bands = cfg.bandLayerIds || {};
            const chars = Array.isArray(bands.characters) ? bands.characters.slice() : [];
            const allIds = cfg.layers.map(l => l.id);
            root._allSceneLayerIds = allIds;
            root._bandSceneLayerIds = {
                characters: chars,
                foreground: Array.isArray(bands.foreground) ? bands.foreground.slice() : []
            };
            root._loadedPackPath = root.packPath;
            root._loadedShowMask = root.showMask;
            root._cachedSceneJson = jsonText;
            syncEffects();
        } catch (e) {
            console.warn("ZzzWallpaperScene parse error:", e);
        }
    }

    function syncEffects() {
        if (!sceneView.ready)
            return;

        const effects = {};

        if (root.rippleActive && root.rippleEnabled) {
            const radius = 0.05 + root.rippleProgress * 2.8;
            const fade = (1.0 - root.rippleProgress) * (1.0 - root.rippleProgress);
            effects["kv_qipang_3d"] = {
                effectMode: 1.0,
                uvAspect: 5.0,
                effectA: Qt.vector4d(root.rippleOriginU, root.rippleOriginV, radius, fade * 1.45 * root.rippleStrength),
                effectB: Qt.vector4d(0.32, 0.82, 1.0, 0.14)
            };
        } else {
            effects["kv_qipang_3d"] = {
                effectMode: 0.0
            };
        }

        const idleDrive = audioSub.running
            ? 0.0
            : (root.bannerStarIdle === "glow" ? 0.22 : (root.bannerStarIdle === "breathe" ? root._starBreath : 0.0));
        if (root.bannerStarEnabled) {
            const d0 = root._starDriveAt(0, 0.08, 0.17, root._audioStarLow, root._audioTimeSec, idleDrive);
            const d1 = root._starDriveAt(1, 0.42, 0.53, root._audioStarMid, root._audioTimeSec, idleDrive);
            const d2 = root._starDriveAt(2, 0.78, 0.89, root._audioStarHigh, root._audioTimeSec, idleDrive);
            const t0 = root._tieredStarColor(root._activeStarColor, 0);
            const t1 = root._tieredStarColor(root._activeStarColor, 1);
            const t2 = root._tieredStarColor(root._activeStarColor, 2);
            effects["kv_da_a"] = {
                effectMode: 4.0,
                effectA: Qt.vector4d(root._audioTimeSec, root.bannerStarBloom, 1.0, root._audioBeatBoost),
                slotEffects: {
                    "da/daqiz20": _starSlotEffect(d0, 0.004, t0, 1.25, 0.16),
                    "da/daqiz19": _starSlotEffect(d0, 0.004, t0, 1.15, 0.08),
                    "da/daqiz18": _starSlotEffect(d1, 0.004, t1, 1.22, 0.14),
                    "da/daqiz17": _starSlotEffect(d1, 0.004, t1, 1.12, 0.08),
                    "da/daqiz16": _starSlotEffect(d2, 0.004, t2, 1.18, 0.12),
                    "da/daqiz15": _starSlotEffect(d2, 0.004, t2, 1.08, 0.08)
                }
            };
        } else {
            effects["kv_da_a"] = {
                effectMode: 0.0,
                slotEffects: ({})
            };
        }

        sceneView.layerEffects = effects;
    }

    function handlePointerMove(normX, normY) {
        if (!root.playing || !sceneView.ready)
            return;
        if (root.parallaxEnabled) {
            root.targetPointerX = normX * 2.0 - 1.0;
            root.targetPointerY = normY * 2.0 - 1.0;
            root.smoothPointerX = root.targetPointerX;
            root.smoothPointerY = root.targetPointerY;
        }
    }

    function handlePointerClick(normX, normY) {
        if (!root.playing || !root.rippleEnabled || !sceneView.ready)
            return;
        const orb = sceneView.layerSlotScreenPos("kv_da_b", "qiu17 flash");
        if (!orb || !orb.valid)
            return;
        const aspect = root.width / Math.max(1.0, root.height);
        const dx = (normX - orb.u) * aspect;
        const dy = normY - orb.v;
        const dist = Math.sqrt(dx * dx + dy * dy);
        if (dist > 0.18)
            return;

        const boardHit = sceneView.screenToLayerPlaneUv("kv_qipang_3d", orb.u, Math.min(0.95, orb.v + 0.16));
        root.rippleOriginU = (boardHit && boardHit.valid) ? Math.max(0.05, Math.min(0.95, boardHit.u)) : 0.45;
        root.rippleOriginV = (boardHit && boardHit.valid) ? Math.max(0.05, Math.min(0.95, boardHit.v)) : 0.35;
        root.rippleActive = true;
        rippleAnim.restart();
    }

    Component.onCompleted: {
        loadSettings();
        _syncPosterCache();
    }
    onPluginServiceChanged: loadSettings()
    onPluginIdChanged: loadSettings()

    FileView {
        id: sceneFile
        path: root.packPath + "/scene/wallpaper-scene.json"
        printErrors: false
        onLoaded: root.applySceneJson(text())
    }

    NumberAnimation {
        id: rippleAnim
        target: root
        property: "rippleProgress"
        from: 0.0
        to: 1.0
        duration: 900
        easing.type: Easing.OutCubic
        onFinished: root.rippleActive = false
    }

    AudioAnalysisSubscription {
        id: audioSub
        active: root._audioSubActive
        probeWhenInactive: root._anyAudioEnabled
        bands: 16
        fps: Math.min(root.fpsLimit, 60)
        sensitivity: Math.round(root.audioPillarSensitivity * 100)
        noiseReduction: 72
        needLevels: true
        onBeat: strength => {
            if (!root.playing || !root._anyAudioEnabled)
                return;
            root._audioBeatBoost = Math.min(1.3, Math.max(root._audioBeatBoost, strength * 0.95));
            const now = root._nowSec();
            const times = [root._beatTimes.x, root._beatTimes.y, root._beatTimes.z, root._beatTimes.w];
            const strengths = [root._beatStrengths.x, root._beatStrengths.y, root._beatStrengths.z, root._beatStrengths.w];
            let oldest = 0;
            for (let i = 1; i < 4; ++i) {
                if (times[i] < times[oldest])
                    oldest = i;
            }
            times[oldest] = now;
            strengths[oldest] = strength;
            root._beatTimes = Qt.vector4d(times[0], times[1], times[2], times[3]);
            root._beatStrengths = Qt.vector4d(strengths[0], strengths[1], strengths[2], strengths[3]);
            root._lastBeatClock = now;
            if (root.bannerStarEnabled && root.bannerStarMode === "flow") {
                root._audioTimeSec = now;
                root.syncEffects();
            }
        }
        onFrame: root._advanceAudioFrame()
    }

    Timer {
        id: audioDecayTimer
        interval: 33
        repeat: true
        running: root.playing && !audioSub.running && (root._audioBeatBoost > 0.002 || root._audioLevelSmooth > 0.002 || root._audioStarLow > 0.002 || root._audioStarMid > 0.002 || root._audioStarHigh > 0.002 || root._starFlowTailActive)
        onTriggered: root._stepAudioDecay(0.80)
    }

    Timer {
        id: starBreatheTimer
        interval: 66
        repeat: true
        running: root.playing && root.bannerStarEnabled && !audioSub.running && root.bannerStarIdle === "breathe"
        onTriggered: {
            const t = root._nowSec();
            root._starBreath = 0.06 + 0.24 * Math.pow(0.5 + 0.5 * Math.sin(t * 2.0 * Math.PI / 5.5), 2);
            root.syncEffects();
        }
    }

    Timer {
        id: posterGrabTimer
        interval: 120
        repeat: false
        onTriggered: root._capturePosterFrame()
    }

    Loader {
        id: posterCaptureLoader
        // Dedicated unsplit view active only on first-run cache miss so split-layer updates never race grabToImage.
        z: -1
        width: 640
        height: Math.max(360, Math.round(640 * root.height / Math.max(1, root.width)))
        active: root._needsPosterCapture && sceneView.ready && root._allSceneLayerIds.length > 0
        asynchronous: false
        sourceComponent: Component {
            SpineSceneView {
                sharedSource: sceneView
                includeLayerIds: root._allSceneLayerIds
            }
        }
    }

    SpineSceneView {
        id: sceneView
        anchors.fill: parent
        playing: root.playing
        maxFps: root.fpsLimit
        fillCrop: root.fillMode !== "Fit" && root.fillMode !== "PreserveAspectFit"
        zoom: root.parallaxEnabled ? (1.0 + 0.045 * root.parallaxStrength) : 1.0
        excludeLayerIds: root._sceneIdsForBands(root.splitStackLayerIds)
        onReadyChanged: {
            if (ready)
                root.syncEffects();
        }
        cameraOffset: root.parallaxEnabled
            ? Qt.vector3d(root.smoothPointerX * 52.0 * root.parallaxStrength,
                          -root.smoothPointerY * 32.0 * root.parallaxStrength,
                          0.0)
            : Qt.vector3d(0.0, 0.0, 0.0)
    }

    Component {
        id: sliceViewComponent

        SpineSceneView {
            id: sliceView
            property var layerIds: []
            property var screenData: null
            property var hostWindow: null
            property bool active: true

            sharedSource: sceneView
            includeLayerIds: root._sceneIdsForBands(sliceView.layerIds)
        }
    }
}
