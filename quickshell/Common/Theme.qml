pragma Singleton
pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import "../DCommon/Common/Shape.js" as Shape
import "../DCommon/Common/Surface.js" as Surface
import "../DCommon/Common/Contrast.js" as Contrast
import Quickshell
import Quickshell.Io
import qs.Common
import qs.DCommon.Common as DCommon
import qs.Services
import "StockThemes.js" as StockThemes
import "GSettings.js" as GSettings

Singleton {
    id: root
    readonly property var log: Log.scoped("Theme")

    readonly property string stateDir: Paths.strip(StandardPaths.writableLocation(StandardPaths.GenericCacheLocation).toString()) + "/dms"
    readonly property bool envDisableMatugen: Quickshell.env("DMS_DISABLE_MATUGEN") === "1" || Quickshell.env("DMS_DISABLE_MATUGEN") === "true"
    readonly property string defaultFontFamily: "Google Sans Flex"
    readonly property string defaultMonoFontFamily: "Fira Code"
    readonly property string defaultDisplayFontFamily: "DM Serif Display"

    readonly property real popupDistance: {
        if (typeof SettingsData === "undefined")
            return 4;
        const defaultBar = SettingsData.getPrimaryBarConfig();
        if (!defaultBar)
            return 4;
        const useAuto = defaultBar.popupGapsAuto ?? true;
        const manualValue = defaultBar.popupGapsManual ?? 4;
        const spacing = defaultBar.spacing ?? 4;
        return useAuto ? Math.max(4, spacing) : manualValue;
    }

    property string currentTheme: "purple"
    property string currentThemeCategory: "generic"
    property bool isLightMode: typeof SessionData !== "undefined" ? SessionData.isLightMode : false
    property bool colorsFileLoadFailed: false

    readonly property string dynamic: "dynamic"
    readonly property string custom: "custom"

    readonly property string homeDir: Paths.strip(StandardPaths.writableLocation(StandardPaths.HomeLocation))
    readonly property string configDir: Paths.strip(StandardPaths.writableLocation(StandardPaths.ConfigLocation))
    readonly property string shellDir: Paths.strip(Qt.resolvedUrl(".").toString()).replace("/Common/", "")
    readonly property string mainDisplayScreen: typeof SettingsData !== "undefined" ? SettingsData.effectiveMainDisplay(Quickshell.screens) : (Quickshell.screens[0]?.name ?? "")
    readonly property string wallpaperSourceScreen: mainDisplayScreen
    readonly property string wallpaperPath: SessionData.getMonitorWallpaper(mainDisplayScreen || (Quickshell.screens[0]?.name ?? ""))
    readonly property string rawWallpaperPath: SessionData.getMonitorWallpaper(wallpaperSourceScreen)
    // A video themes from its extracted frame, which can arrive after the wallpaper is set.
    readonly property string wallpaperImagePath: VideoWallpaperService.imageFor(rawWallpaperPath)
    readonly property bool wallpaperFramePending: VideoWallpaperService.framePending(rawWallpaperPath)
    property bool _themeAwaitsFrame: false
    readonly property string materialWallpaperSeed: SessionData.getMonitorMaterialWallpaper(wallpaperSourceScreen).seed

    property bool matugenAvailable: false
    property var workerRunning: false
    property var pendingThemeRequest: null

    signal matugenCompleted(string mode, string result)
    property var matugenColors: ({})
    property string _appliedColorsText: ""
    property var _pendingGenerateParams: null
    property int _colorsRetryCount: 0
    property double _lastGenerateMs: 0
    property string _matugenRunKey: ""
    property var _workerStderr: []
    property bool _workerStderrUsage: false
    readonly property int _workerStderrKeep: 8
    readonly property string themeTroubleshootingUrl: "https://duxlabs.dev/docs/dms/application-themes#troubleshooting"

    property bool blurLayersActive: false
    property bool matugenToastSuppressed: false

    property var _screenPalettes: ({})
    property var _screenPaletteKeys: ({})
    property var _screenPaletteSeqs: ({})
    property var _screenAwaitsFrame: ({})
    property int screenPaletteRevision: 0

    signal screenTransitionNeeded
    signal themeGenerationStarting

    ThemePalette {
        id: mainPalette

        screenName: root.mainDisplayScreen
        matugenColors: root.matugenColors
        isLightMode: root.isLightMode
        currentTheme: root.currentTheme
        customThemeData: root.customThemeData
        customThemeRawData: root.customThemeRawData
        blurLayersActive: root.blurLayersActive
        connectedSurfaceBlurEnabled: root.connectedSurfaceBlurEnabled
        popupTransparency: root.popupTransparency
        notepadTransparency: root.notepadTransparency
        floatingWindowTransparency: root.floatingWindowTransparency
        floatingWindowForegroundLayers: root.floatingWindowForegroundLayers
        floatingWindowForegroundTransparency: root.floatingWindowForegroundTransparency
        foregroundLayers: root.foregroundLayers
        foregroundLayerTransparency: root.foregroundLayerTransparency
        notificationForegroundLayers: root.notificationForegroundLayers
        blurLayerOutlineOpacity: root.blurLayerOutlineOpacity
        stateLayerHover: root.stateLayerHover
        stateLayerFocus: root.stateLayerFocus
        stateLayerPressed: root.stateLayerPressed
        stateLayerDrag: root.stateLayerDrag
        settingsData: typeof SettingsData !== "undefined" ? SettingsData : null
        themeOwner: root
    }

    Component {
        id: screenPaletteComponent

        ThemePalette {
            isLightMode: root.isLightMode
            currentTheme: root.currentTheme
            customThemeData: root.customThemeData
            customThemeRawData: root.customThemeRawData
            blurLayersActive: root.blurLayersActive
            connectedSurfaceBlurEnabled: root.connectedSurfaceBlurEnabled
            popupTransparency: root.popupTransparency
            notepadTransparency: root.notepadTransparency
            floatingWindowTransparency: root.floatingWindowTransparency
            floatingWindowForegroundLayers: root.floatingWindowForegroundLayers
            floatingWindowForegroundTransparency: root.floatingWindowForegroundTransparency
            foregroundLayers: root.foregroundLayers
            foregroundLayerTransparency: root.foregroundLayerTransparency
            notificationForegroundLayers: root.notificationForegroundLayers
            blurLayerOutlineOpacity: root.blurLayerOutlineOpacity
            stateLayerHover: root.stateLayerHover
            stateLayerFocus: root.stateLayerFocus
            stateLayerPressed: root.stateLayerPressed
            stateLayerDrag: root.stateLayerDrag
            settingsData: typeof SettingsData !== "undefined" ? SettingsData : null
            themeOwner: root
        }
    }

    function forScreen(screenName) {
        void screenPaletteRevision;
        if (currentTheme !== dynamic || !screenName || typeof SettingsData === "undefined")
            return root;
        if (!SettingsData.isDisplayThemeIndependent(screenName))
            return root;
        return _screenPalettes[screenName] ?? root;
    }

    function ofWindow(win) {
        return (win && win.dmsPalette) ? win.dmsPalette : root;
    }

    function syncAllScreenPalettes() {
        const screens = Quickshell.screens || [];
        const desired = {};
        if (currentTheme === dynamic && typeof SettingsData !== "undefined" && typeof SessionData !== "undefined" && SessionData.perMonitorWallpaper) {
            for (const s of screens) {
                if (s && s.name && SettingsData.isDisplayThemeIndependent(s.name))
                    desired[s.name] = true;
            }
        }

        let topologyChanged = false;
        const nextPalettes = Object.assign({}, _screenPalettes);
        const existingKeys = Object.keys(nextPalettes);
        for (const name of existingKeys) {
            if (!desired[name]) {
                if (nextPalettes[name])
                    nextPalettes[name].destroy();
                delete nextPalettes[name];
                delete _screenPaletteKeys[name];
                delete _screenPaletteSeqs[name];
                delete _screenAwaitsFrame[name];
                topologyChanged = true;
            }
        }

        for (const name of Object.keys(desired)) {
            if (!nextPalettes[name]) {
                nextPalettes[name] = screenPaletteComponent.createObject(root, {
                    "screenName": name,
                    "matugenColors": root.matugenColors
                });
                topologyChanged = true;
            }
        }

        _screenPalettes = nextPalettes;
        if (topologyChanged)
            screenPaletteRevision++;

        for (const name of Object.keys(desired))
            syncScreenPalette(name);
    }

    function syncScreenPalette(screenName) {
        if (!screenName || !_screenPalettes[screenName])
            return;
        if (!matugenAvailable || currentTheme !== dynamic || typeof SettingsData === "undefined" || typeof SessionData === "undefined")
            return;
        if (!SettingsData.isDisplayThemeIndependent(screenName))
            return;

        const rawPath = SessionData.getMonitorWallpaper(screenName);
        const imgPath = VideoWallpaperService.imageFor(rawPath);
        const pendingFrame = VideoWallpaperService.framePending(rawPath);
        if (!imgPath && pendingFrame) {
            _screenAwaitsFrame[screenName] = true;
            return;
        }
        delete _screenAwaitsFrame[screenName];

        const seedFallback = SessionData.getMonitorMaterialWallpaper(screenName).seed || "#6750A4";
        const source = imgPath || SettingsData.matugenSeedColor || seedFallback;
        const kind = source.startsWith("#") ? "hex" : "image";
        const mode = SessionData.isLightMode ? "light" : "dark";
        const matugenType = SettingsData.matugenScheme || "scheme-tonal-spot";
        const contrast = SettingsData.matugenContrast ?? 0;
        const sourceMode = SettingsData.matugenSourceMode || "dominant";
        const spec = SettingsData.matugenSpec || "2021";
        const runKey = [kind, source, mode, matugenType, contrast, sourceMode, spec].join("|");
        if (_screenPaletteKeys[screenName] === runKey)
            return;

        if (!DMSService.isConnected)
            return;

        const seq = (_screenPaletteSeqs[screenName] ?? 0) + 1;
        _screenPaletteSeqs[screenName] = seq;
        DMSService.extractMatugenPalette({
            "stateDir": root.stateDir,
            "shellDir": root.shellDir,
            "configDir": root.configDir,
            "kind": kind,
            "value": source,
            "mode": mode,
            "matugenType": matugenType,
            "contrast": contrast,
            "sourceMode": sourceMode,
            "seedColor": SettingsData.matugenSeedColor || "",
            "spec": spec
        }, response => {
            if ((_screenPaletteSeqs[screenName] ?? 0) !== seq)
                return;
            const pal = _screenPalettes[screenName];
            if (!pal)
                return;
            if (response && !response.error && response.result && response.result.colors) {
                try {
                    pal.matugenColors = JSON.parse(response.result.colors);
                    _screenPaletteKeys[screenName] = runKey;
                } catch (e) {
                    log.warn("Failed to parse extracted palette for", screenName, e);
                }
            }
        });
    }

    readonly property var dank16: mainPalette.dank16
    property var customThemeData: null
    property var customThemeRawData: null
    readonly property var currentThemeVariants: customThemeRawData?.variants || null
    readonly property string currentThemeId: customThemeRawData?.id || ""
    readonly property string currentThemeLabel: {
        if (currentTheme === dynamic)
            return I18n.tr("Dynamic", "dynamic theme name");
        const name = getThemeColors(currentThemeName)?.name || customThemeRawData?.name;
        if (name)
            return name;
        const file = typeof SettingsData !== "undefined" ? SettingsData.customThemeFile : "";
        return file ? file.split("/").pop() : "";
    }

    Component.onCompleted: {
        Proc.runCommand("matugenCheck", ["sh", "-c", "command -v matugen"], (output, code) => {
            matugenAvailable = (code === 0) && !envDisableMatugen;
            generateSystemThemesFromCurrentTheme();
            syncAllScreenPalettes();
        }, 0);
        if (typeof SessionData !== "undefined") {
            SessionData.isLightModeChanged.connect(root.onLightModeChanged);
        }

        if (typeof SettingsData !== "undefined" && SettingsData.currentThemeName) {
            switchTheme(SettingsData.currentThemeName, false, false);
            const currentIsLight = (typeof SessionData !== "undefined") ? SessionData.isLightMode : false;
            SettingsData.updateCosmicThemeMode(currentIsLight);
        }
    }

    onCurrentThemeChanged: syncAllScreenPalettes()
    onIsLightModeChanged: syncAllScreenPalettes()

    Connections {
        target: typeof SessionData !== "undefined" ? SessionData : null
        function onPerMonitorWallpaperChanged() {
            root.syncAllScreenPalettes();
        }
        function onMonitorWallpapersChanged() {
            root.syncAllScreenPalettes();
        }
    }

    Connections {
        target: Quickshell
        function onScreensChanged() {
            root.syncAllScreenPalettes();
        }
    }

    Connections {
        target: typeof VideoWallpaperService !== "undefined" ? VideoWallpaperService : null
        function onPostersChanged() {
            if (Object.keys(root._screenAwaitsFrame).length > 0)
                root.syncAllScreenPalettes();
        }
    }

    Connections {
        target: typeof DMSService !== "undefined" ? DMSService : null
        function onIsConnectedChanged() {
            if (DMSService.isConnected && Object.keys(root._screenPalettes).length > 0)
                root.syncAllScreenPalettes();
        }
    }

    function getMatugenColor(path, fallback) {
        return mainPalette.getMatugenColor(path, fallback);
    }

    function getMatugenColorForMode(colorMode, path, fallback) {
        return mainPalette.getMatugenColorForMode(colorMode, path, fallback);
    }

    function extractCurrentTheme(themeName) {
        var name = themeName || "Extracted Theme";
        var dark = {};
        var light = {};

        if (currentTheme === dynamic) {
            dark = buildExtractedDynamicMode("dark", name + " Dark");
            light = buildExtractedDynamicMode("light", name + " Light");
        } else if (currentTheme === custom && customThemeRawData) {
            var rawDark = customThemeRawData.dark || null;
            var rawLight = customThemeRawData.light || null;
            if (rawDark) {
                dark = JSON.parse(JSON.stringify(rawDark));
                if (!dark.name)
                    dark.name = name + " Dark";
            } else if (rawLight) {
                dark = buildExtractedDynamicMode("dark", name + " Dark");
            } else {
                dark = currentThemeData ? JSON.parse(JSON.stringify(currentThemeData)) : {};
                dark.name = name + " Dark";
            }
            if (rawLight) {
                light = JSON.parse(JSON.stringify(rawLight));
                if (!light.name)
                    light.name = name + " Light";
            } else if (rawDark) {
                light = buildExtractedDynamicMode("light", name + " Light");
            } else {
                light = currentThemeData ? JSON.parse(JSON.stringify(currentThemeData)) : {};
                light.name = name + " Light";
            }
        } else {
            var darkTheme = StockThemes.getThemeByName(currentTheme, false);
            var lightTheme = StockThemes.getThemeByName(currentTheme, true);
            dark = darkTheme ? JSON.parse(JSON.stringify(darkTheme)) : {};
            light = lightTheme ? JSON.parse(JSON.stringify(lightTheme)) : {};
            dark.name = name + " Dark";
            light.name = name + " Light";
        }

        return JSON.stringify({
            dark: dark,
            light: light
        }, null, 2);
    }

    function buildExtractedDynamicMode(colorMode, name) {
        return mainPalette.buildExtractedDynamicMode(colorMode, name);
    }

    readonly property var currentThemeData: mainPalette.currentThemeData

    readonly property var availableMatugenSchemes: {
        const schemes = _matugenSchemeDefs;
        const seen = {};
        for (let i = 0; i < schemes.length; i++) {
            const label = schemes[i].label;
            if (seen[label] === undefined) {
                seen[label] = true;
                continue;
            }
            // duplicate translations otherwise collapse the label-keyed dropdown onto one scheme (#3154)
            schemes[i].label = label + " (" + schemes[i].value.replace("scheme-", "") + ")";
        }
        return schemes;
    }

    readonly property var _matugenSchemeDefs: [({
                "value": "scheme-tonal-spot",
                "spec2025": true,
                "label": I18n.tr("Tonal Spot", "matugen color scheme option"),
                "description": I18n.tr("Balanced palette with focused accents (default).")
            }), ({
                "value": "scheme-vibrant",
                "spec2025": true,
                "label": I18n.tr("Vibrant", "matugen color scheme option"),
                "description": I18n.tr("Lively palette with saturated accents.")
            }), ({
                "value": "scheme-content",
                "label": I18n.tr("Content", "matugen color scheme option"),
                "description": I18n.tr("Derives colors that closely match the underlying image.")
            }), ({
                "value": "scheme-expressive",
                "spec2025": true,
                "label": I18n.tr("Expressive", "matugen color scheme option"),
                "description": I18n.tr("Vibrant palette with playful saturation.")
            }), ({
                "value": "scheme-fidelity",
                "label": I18n.tr("Fidelity", "matugen color scheme option"),
                "description": I18n.tr("High-fidelity palette that preserves source hues.")
            }), ({
                "value": "scheme-fruit-salad",
                "label": I18n.tr("Fruit Salad", "matugen color scheme option"),
                "description": I18n.tr("Colorful mix of bright contrasting accents.")
            }), ({
                "value": "scheme-monochrome",
                "label": I18n.tr("Monochrome", "matugen color scheme option"),
                "description": I18n.tr("Minimal palette built around a single hue.")
            }), ({
                "value": "scheme-neutral",
                "spec2025": true,
                "label": I18n.tr("Neutral", "matugen color scheme option"),
                "description": I18n.tr("Muted palette with subdued, calming tones.")
            }), ({
                "value": "scheme-rainbow",
                "label": I18n.tr("Rainbow", "matugen color scheme option"),
                "description": I18n.tr("Diverse palette spanning the full spectrum.")
            }), ({
                "value": "scheme-smart",
                "label": I18n.tr("Smart", "matugen color scheme option"),
                "description": I18n.tr("Automatically picks the scheme variant based on the wallpaper.")
            })]

    function getMatugenScheme(value) {
        const schemes = availableMatugenSchemes;
        for (var i = 0; i < schemes.length; i++) {
            if (schemes[i].value === value)
                return schemes[i];
        }
        return schemes[0];
    }

    readonly property var availableSourceModes: [({
                "value": "dominant",
                "label": I18n.tr("Dominant", "matugen source color option")
            }), ({
                "value": "colorful",
                "label": I18n.tr("Colorful", "matugen source color option")
            }), ({
                "value": "darkness",
                "label": I18n.tr("Darkest", "matugen source color option")
            }), ({
                "value": "lightness",
                "label": I18n.tr("Lightest", "matugen source color option")
            }), ({
                "value": "saturation",
                "label": I18n.tr("Most Saturated", "matugen source color option")
            }), ({
                "value": "less-saturation",
                "label": I18n.tr("Least Saturated", "matugen source color option")
            }), ({
                "value": "value",
                "label": I18n.tr("Most Vivid", "matugen source color option")
            })]

    function getSourceMode(value) {
        const modes = availableSourceModes;
        for (var i = 0; i < modes.length; i++) {
            if (modes[i].value === value)
                return modes[i];
        }
        return modes[0];
    }

    property color primary: mainPalette.primary
    property color primaryText: mainPalette.primaryText
    property color secondary: mainPalette.secondary
    property color tertiary: mainPalette.tertiary
    property color surface: mainPalette.surface
    property color surfaceText: mainPalette.surfaceText
    property color surfaceVariant: mainPalette.surfaceVariant
    property color surfaceVariantText: mainPalette.surfaceVariantText
    property color surfaceTint: mainPalette.surfaceTint
    property color background: mainPalette.background
    property color backgroundText: mainPalette.backgroundText
    property color outline: mainPalette.outline
    property color outlineVariant: mainPalette.outlineVariant
    property color surfaceContainerLowest: mainPalette.surfaceContainerLowest
    property color surfaceContainerLow: mainPalette.surfaceContainerLow
    property color surfaceContainer: mainPalette.surfaceContainer
    property color surfaceContainerHigh: mainPalette.surfaceContainerHigh
    property color surfaceContainerHighest: mainPalette.surfaceContainerHighest
    property color surfaceBright: mainPalette.surfaceBright
    property color surfaceDim: mainPalette.surfaceDim
    readonly property color hostSurface: mainPalette.hostSurface
    readonly property color cardSurface: mainPalette.cardSurface
    readonly property color chipSurface: mainPalette.chipSurface
    readonly property color chipSurfaceNested: mainPalette.chipSurfaceNested
    readonly property color tooltipSurface: mainPalette.tooltipSurface
    readonly property color tooltipText: mainPalette.tooltipText
    readonly property real containerSaturation: mainPalette.containerSaturation
    readonly property real containerTint: mainPalette.containerTint
    property color primaryContainer: mainPalette.primaryContainer
    property color secondaryContainer: mainPalette.secondaryContainer
    property color tertiaryContainer: mainPalette.tertiaryContainer
    readonly property real selectedContainerTint: mainPalette.selectedContainerTint
    readonly property bool themedSelectedContainer: mainPalette.themedSelectedContainer
    readonly property color selectedContainer: mainPalette.selectedContainer
    readonly property color accentOnSelectedContainer: mainPalette.accentOnSelectedContainer
    readonly property color accentOnPrimaryContainer: mainPalette.accentOnPrimaryContainer
    readonly property var accents: mainPalette.accents
    property color inversePrimary: mainPalette.inversePrimary
    property color inverseSurface: mainPalette.inverseSurface
    property color inverseOnSurface: mainPalette.inverseOnSurface

    // on<Role> next to a <role> property parses as a signal handler; only Binding elements assign them.
    property color onSurface
    property color onSurfaceVariant
    property color onPrimary
    property color onPrimaryContainer
    property color onSecondaryContainer
    property color onError
    property color onErrorContainer
    property color onTertiaryContainer
    property color onSelectedContainer
    property color onSurface_10: mainPalette.onSurface_10
    property color onSurface_12: mainPalette.onSurface_12
    property color onSurface_38: mainPalette.onSurface_38
    property color onSurfaceVariant_30: mainPalette.onSurfaceVariant_30
    property color onSurfaceVariant_40
    readonly property list<QtObject> roleBindings: [
        Binding {
            target: root
            property: "onSurfaceVariant_40"
            value: mainPalette.onSurfaceVariant_40
        },
        Binding {
            target: root
            property: "onError"
            value: mainPalette.onError
        },
        Binding {
            target: root
            property: "onErrorContainer"
            value: mainPalette.onErrorContainer
        },
        Binding {
            target: root
            property: "onSurface"
            value: mainPalette.onSurface
        },
        Binding {
            target: root
            property: "onSurfaceVariant"
            value: mainPalette.onSurfaceVariant
        },
        Binding {
            target: root
            property: "onPrimary"
            value: mainPalette.onPrimary
        },
        Binding {
            target: root
            property: "onPrimaryContainer"
            value: mainPalette.onPrimaryContainer
        },
        Binding {
            target: root
            property: "onSecondaryContainer"
            value: mainPalette.onSecondaryContainer
        },
        Binding {
            target: root
            property: "onTertiaryContainer"
            value: mainPalette.onTertiaryContainer
        },
        Binding {
            target: root
            property: "onSelectedContainer"
            value: mainPalette.onSelectedContainer
        }
    ]
    readonly property var onContainerCandidates: mainPalette.onContainerCandidates
    readonly property real tonalTintAlpha: 0.16

    property color error: mainPalette.error
    property color errorContainer: mainPalette.errorContainer
    property color warning: mainPalette.warning
    property color info: mainPalette.info
    property color tempWarning: mainPalette.tempWarning
    property color tempDanger: mainPalette.tempDanger
    property color success: mainPalette.success

    property color primaryHover: mainPalette.primaryHover
    property color primaryHoverLight: mainPalette.primaryHoverLight
    property color primaryPressed: mainPalette.primaryPressed
    property color primarySelected: mainPalette.primarySelected
    property color primaryBackground: mainPalette.primaryBackground

    property color secondaryHover: mainPalette.secondaryHover

    property color surfaceHover: mainPalette.surfaceHover
    property color surfacePressed: mainPalette.surfacePressed
    property color surfaceSelected: mainPalette.surfaceSelected
    property color surfaceLight: mainPalette.surfaceLight
    property color surfaceVariantAlpha: mainPalette.surfaceVariantAlpha

    readonly property bool foregroundLayers: typeof SettingsData === "undefined" || (SettingsData.blurForegroundLayers ?? true)
    readonly property bool blurForegroundLayers: blurLayersActive && foregroundLayers
    readonly property bool transparentBlurLayers: blurLayersActive && !foregroundLayers
    readonly property real foregroundLayerTransparency: typeof SettingsData === "undefined" ? 1.0 : (SettingsData.foregroundLayerTransparency ?? 1.0)
    readonly property bool notificationForegroundLayers: typeof SettingsData === "undefined" || (SettingsData.notificationForegroundLayers ?? true)
    readonly property color readableSurface: mainPalette.readableSurface
    readonly property color readableSurfaceHigh: mainPalette.readableSurfaceHigh
    readonly property color floatingSurface: mainPalette.floatingSurface
    readonly property color floatingSurfaceHigh: mainPalette.floatingSurfaceHigh
    readonly property bool floatingWindowSynced: typeof SettingsData === "undefined" || (SettingsData.floatingWindowSyncGlobal ?? true)
    readonly property real floatingWindowTransparency: {
        if (typeof SettingsData === "undefined" || floatingWindowSynced)
            return popupTransparency;
        return SettingsData.floatingWindowTransparency ?? 1.0;
    }
    readonly property bool floatingWindowForegroundLayers: floatingWindowSynced ? foregroundLayers : (SettingsData.floatingWindowForegroundLayers ?? true)
    readonly property real floatingWindowForegroundTransparency: {
        if (typeof SettingsData === "undefined" || floatingWindowSynced)
            return foregroundLayerTransparency;
        return SettingsData.floatingWindowForegroundTransparency ?? 1.0;
    }
    readonly property real foregroundAlpha: mainPalette.foregroundAlpha
    readonly property real floatingWindowForegroundAlpha: mainPalette.floatingWindowForegroundAlpha

    function isFloatingWindow(item) {
        return Surface.isFloatingWindow(item);
    }

    function accent(name) {
        return mainPalette.accent(name);
    }

    function foregroundColor(baseColor, floatingWindow = false) {
        return mainPalette.foregroundColor(baseColor, floatingWindow);
    }

    readonly property color floatingWindowSurface: mainPalette.floatingWindowSurface
    readonly property color floatingWindowSurfaceHigh: mainPalette.floatingWindowSurfaceHigh
    readonly property color floatingWindowNestedSurface: mainPalette.floatingWindowNestedSurface
    readonly property color notepadWindowSurface: mainPalette.notepadWindowSurface
    readonly property color nestedSurface: mainPalette.nestedSurface
    readonly property color notificationFloatingSurface: mainPalette.notificationFloatingSurface
    readonly property color notificationFloatingSurfaceHigh: mainPalette.notificationFloatingSurfaceHigh
    readonly property color notificationNestedSurface: mainPalette.notificationNestedSurface
    readonly property color notificationChipSurface: mainPalette.notificationChipSurface
    readonly property real blurLayerOutlineOpacity: Math.max(0, Math.min(1, typeof SettingsData === "undefined" ? 0 : (SettingsData.blurLayerOutlineOpacity ?? 0)))
    readonly property real layerOutlineOpacity: blurLayerOutlineOpacity
    readonly property int layerOutlineWidth: mainPalette.layerOutlineWidth
    readonly property real floatingWindowFieldAlpha: mainPalette.floatingWindowFieldAlpha
    readonly property color floatingWindowFieldColor: mainPalette.floatingWindowFieldColor
    readonly property real popupFieldAlpha: mainPalette.popupFieldAlpha
    readonly property color popupFieldColor: mainPalette.popupFieldColor
    readonly property color popupFieldBorderColor: mainPalette.popupFieldBorderColor
    readonly property color popupFieldFocusedBorderColor: mainPalette.popupFieldFocusedBorderColor
    readonly property color floatingWindowFieldBorderColor: mainPalette.floatingWindowFieldBorderColor
    readonly property color floatingWindowFieldFocusedBorderColor: mainPalette.floatingWindowFieldFocusedBorderColor
    property color surfaceTextHover: mainPalette.surfaceTextHover
    property color surfaceTextAlpha: mainPalette.surfaceTextAlpha

    function surfaceRoleColor(mode, customColor, fallback) {
        return mainPalette.surfaceRoleColor(mode, customColor, fallback);
    }

    readonly property real avatarRingWidth: SettingsData.avatarRing === "none" ? 0 : outlineWidth
    readonly property color avatarRingColor: mainPalette.avatarRingColor

    function wallpaperThemeData(light) {
        return mainPalette.wallpaperThemeData(light);
    }

    function wallpaperPalette(light = isLightMode) {
        return mainPalette.wallpaperPalette(light);
    }

    function roleColor(mode) {
        return mainPalette.roleColor(mode);
    }
    property color surfaceTextLight: mainPalette.surfaceTextLight
    property color surfaceTextSecondary: mainPalette.surfaceTextSecondary
    property color surfaceTextMedium: mainPalette.surfaceTextMedium

    property color outlineButton: mainPalette.outlineButton
    property color outlineLight: mainPalette.outlineLight
    property color outlineMedium: mainPalette.outlineMedium
    property color outlineStrong: mainPalette.outlineStrong
    property color outlineHeavy: mainPalette.outlineHeavy

    property color errorHover: mainPalette.errorHover
    property color errorPressed: mainPalette.errorPressed
    property color errorSelected: mainPalette.errorSelected
    property color warningHover: mainPalette.warningHover

    readonly property color ccTileActiveBg: mainPalette.ccTileActiveBg
    readonly property color ccPillInactiveBg: mainPalette.ccPillInactiveBg
    readonly property color ccIconBoxInactiveBg: mainPalette.ccIconBoxInactiveBg
    readonly property color ccTileActiveText: mainPalette.ccTileActiveText
    readonly property color buttonBg: mainPalette.buttonBg
    readonly property color buttonText: mainPalette.buttonText
    readonly property color buttonHover: mainPalette.buttonHover
    readonly property color buttonPressed: mainPalette.buttonPressed
    readonly property color circularWavyProgressColor: mainPalette.circularWavyProgressColor
    readonly property color circularWavyProgressTrackColor: mainPalette.circularWavyProgressTrackColor
    readonly property color blurBorderColor: mainPalette.blurBorderColor

    readonly property bool elevationEnabled: typeof SettingsData !== "undefined" && (SettingsData.m3ElevationEnabled ?? true)
    readonly property real elevationBlurMax: typeof SettingsData !== "undefined" && SettingsData.m3ElevationIntensity !== undefined ? Math.min(128, Math.max(32, SettingsData.m3ElevationIntensity * 2)) : 64

    readonly property real _elevMult: typeof SettingsData !== "undefined" && SettingsData.m3ElevationIntensity !== undefined ? SettingsData.m3ElevationIntensity / 12 : 1
    readonly property real _opMult: typeof SettingsData !== "undefined" && SettingsData.m3ElevationOpacity !== undefined ? SettingsData.m3ElevationOpacity / 60 : 1
    function normalizeElevationDirection(direction) {
        switch (direction) {
        case "top":
        case "topLeft":
        case "topRight":
        case "bottom":
        case "bottomLeft":
        case "bottomRight":
        case "left":
        case "right":
        case "autoBar":
            return direction;
        default:
            return "top";
        }
    }

    readonly property string elevationLightDirection: {
        if (typeof SettingsData === "undefined" || !SettingsData.m3ElevationLightDirection)
            return "top";
        switch (SettingsData.m3ElevationLightDirection) {
        case "autoBar":
        case "top":
        case "topLeft":
        case "topRight":
        case "bottom":
            return SettingsData.m3ElevationLightDirection;
        default:
            return "top";
        }
    }
    readonly property real _elevDiagRatio: 0.55
    readonly property string _globalElevationDirForTokens: {
        const normalized = normalizeElevationDirection(elevationLightDirection);
        return normalized === "autoBar" ? "top" : normalized;
    }
    readonly property real _elevDirX: {
        switch (_globalElevationDirForTokens) {
        case "topLeft":
        case "bottomLeft":
        case "left":
            return 1;
        case "topRight":
        case "bottomRight":
        case "right":
            return -1;
        default:
            return 0;
        }
    }
    readonly property real _elevDirY: {
        switch (_globalElevationDirForTokens) {
        case "bottom":
        case "bottomLeft":
        case "bottomRight":
            return -1;
        case "left":
        case "right":
            return 0;
        default:
            return 1;
        }
    }
    readonly property real _elevDirXScale: (_globalElevationDirForTokens === "left" || _globalElevationDirForTokens === "right") ? 1 : _elevDiagRatio

    readonly property var elevationLevel1: ({
            blurPx: 4 * _elevMult,
            offsetX: 1 * _elevMult * _elevDirXScale * _elevDirX,
            offsetY: 1 * _elevMult * _elevDirY,
            spreadPx: 0,
            alpha: 0.2 * _opMult
        })
    readonly property var elevationLevel2: ({
            blurPx: 8 * _elevMult,
            offsetX: 4 * _elevMult * _elevDirXScale * _elevDirX,
            offsetY: 4 * _elevMult * _elevDirY,
            spreadPx: 0,
            alpha: 0.25 * _opMult
        })
    readonly property var elevationLevel3: ({
            blurPx: 12 * _elevMult,
            offsetX: 6 * _elevMult * _elevDirXScale * _elevDirX,
            offsetY: 6 * _elevMult * _elevDirY,
            spreadPx: 0,
            alpha: 0.3 * _opMult
        })
    readonly property var elevationLevel4: ({
            blurPx: 16 * _elevMult,
            offsetX: 8 * _elevMult * _elevDirXScale * _elevDirX,
            offsetY: 8 * _elevMult * _elevDirY,
            spreadPx: 0,
            alpha: 0.3 * _opMult
        })
    readonly property var elevationLevel5: ({
            blurPx: 20 * _elevMult,
            offsetX: 10 * _elevMult * _elevDirXScale * _elevDirX,
            offsetY: 10 * _elevMult * _elevDirY,
            spreadPx: 0,
            alpha: 0.3 * _opMult
        })

    function elevationOffsetMagnitude(level, fallback, direction) {
        if (!level) {
            return fallback !== undefined ? Math.abs(fallback) : 0;
        }
        const yMag = Math.abs(level.offsetY !== undefined ? level.offsetY : 0);
        if (yMag > 0)
            return yMag;
        const xMag = Math.abs(level.offsetX !== undefined ? level.offsetX : 0);
        if (xMag > 0) {
            if (direction === "left" || direction === "right")
                return xMag;
            return xMag / _elevDiagRatio;
        }
        return fallback !== undefined ? Math.abs(fallback) : 0;
    }

    function elevationOffsetXFor(level, direction, fallback) {
        const dir = normalizeElevationDirection(direction || elevationLightDirection);
        const mag = elevationOffsetMagnitude(level, fallback, dir);
        switch (dir) {
        case "topLeft":
        case "bottomLeft":
            return mag * _elevDiagRatio;
        case "topRight":
        case "bottomRight":
            return -mag * _elevDiagRatio;
        case "left":
            return mag;
        case "right":
            return -mag;
        default:
            return 0;
        }
    }

    function elevationOffsetYFor(level, direction, fallback) {
        const dir = normalizeElevationDirection(direction || elevationLightDirection);
        const mag = elevationOffsetMagnitude(level, fallback, dir);
        switch (dir) {
        case "bottom":
        case "bottomLeft":
        case "bottomRight":
            return -mag;
        case "left":
        case "right":
            return 0;
        default:
            return mag;
        }
    }

    function elevationOffsetX(level, fallback) {
        return elevationOffsetXFor(level, elevationLightDirection, fallback);
    }

    function elevationOffsetY(level, fallback) {
        return elevationOffsetYFor(level, elevationLightDirection, fallback);
    }

    function elevationRenderPadding(level, direction, fallbackOffset, extraPadding, minPadding) {
        const dir = direction !== undefined ? direction : elevationLightDirection;
        const blur = (level && level.blurPx !== undefined) ? Math.max(0, level.blurPx) : 0;
        const spread = (level && level.spreadPx !== undefined) ? Math.max(0, level.spreadPx) : 0;
        const fallback = fallbackOffset !== undefined ? fallbackOffset : 0;
        const extra = extraPadding !== undefined ? extraPadding : 8;
        const minPad = minPadding !== undefined ? minPadding : 16;
        const offsetX = Math.abs(elevationOffsetXFor(level, dir, fallback));
        const offsetY = Math.abs(elevationOffsetYFor(level, dir, fallback));
        return Math.max(minPad, blur + spread + Math.max(offsetX, offsetY) + extra);
    }

    function elevationShadowColor(level) {
        return mainPalette.elevationShadowColor(level);
    }

    function elevationAmbient(level) {
        return mainPalette.elevationAmbient(level);
    }

    readonly property int currentAnimationBaseDuration: typeof SettingsData !== "undefined" ? SettingsData.animationDuration : 250
    readonly property int currentAnimationSpeed: currentAnimationBaseDuration > 0 ? SettingsData.AnimationSpeed.Custom : SettingsData.AnimationSpeed.None

    readonly property int shorterDuration: Math.round(currentAnimationBaseDuration * 0.2)
    readonly property int shortDuration: Math.round(currentAnimationBaseDuration * 0.3)
    readonly property bool snapListModelChanges: shortDuration <= 0
    readonly property int mediumDuration: Math.round(currentAnimationBaseDuration * 0.6)
    readonly property int longDuration: currentAnimationBaseDuration
    readonly property int extraLongDuration: currentAnimationBaseDuration * 2
    readonly property int standardEasing: Easing.OutCubic
    readonly property int emphasizedEasing: Easing.OutQuart

    readonly property var expressiveCurves: {
        "emphasized": [0.05, 0, 2 / 15, 0.06, 1 / 6, 0.4, 5 / 24, 0.82, 0.25, 1, 1, 1],
        "emphasizedAccel": [0.3, 0, 0.8, 0.15, 1, 1],
        "emphasizedDecel": [0.05, 0.7, 0.1, 1, 1, 1],
        "standard": [0.2, 0, 0, 1, 1, 1],
        "standardAccel": [0.3, 0, 1, 1, 1, 1],
        "standardDecel": [0, 0, 0, 1, 1, 1],
        "expressiveFastSpatial": [0.42, 1.67, 0.21, 0.9, 1, 1],
        "expressiveDefaultSpatial": [0.38, 1.21, 0.22, 1, 1, 1],
        "expressiveSlowSpatial": [0.39, 1.29, 0.35, 0.98, 1, 1],
        "expressiveFastEffects": [0.31, 0.94, 0.34, 1, 1, 1],
        "expressiveEffects": [0.34, 0.8, 0.34, 1, 1, 1],
        "expressiveSlowEffects": [0.34, 0.88, 0.34, 1, 1, 1]
    }

    // Theme is the canonical access point for animation variant state. The
    // aliases below forward to AnimVariants.qml so consumers don't need two
    // imports. ~200 call sites read through Theme.variantEnterCurve /
    // Theme.isConnectedEffect / etc. — do NOT migrate to AnimVariants directly.
    readonly property list<real> variantEnterCurve: AnimVariants.variantEnterCurve
    readonly property list<real> variantExitCurve: AnimVariants.variantExitCurve
    readonly property list<real> variantModalEnterCurve: AnimVariants.variantModalEnterCurve
    readonly property list<real> variantModalExitCurve: AnimVariants.variantModalExitCurve
    readonly property list<real> variantPopoutEnterCurve: AnimVariants.variantPopoutEnterCurve
    readonly property list<real> variantPopoutExitCurve: AnimVariants.variantPopoutExitCurve
    readonly property list<real> variantPopoutResizeCurve: AnimVariants.variantPopoutResizeCurve
    readonly property real variantEnterDurationFactor: AnimVariants.variantEnterDurationFactor
    readonly property real variantExitDurationFactor: AnimVariants.variantExitDurationFactor
    readonly property real variantOpacityDurationScale: AnimVariants.variantOpacityDurationScale
    readonly property bool isDirectionalEffect: AnimVariants.isDirectionalEffect
    readonly property bool isFluidEffect: AnimVariants.isFluidEffect
    readonly property bool isDepthEffect: AnimVariants.isDepthEffect
    readonly property bool isConnectedEffect: AnimVariants.isConnectedEffect
    readonly property real connectedCornerRadius: {
        if (typeof SettingsData === "undefined")
            return 12;
        return FrameTransitionState.effectiveConnectedFrameModeActive ? SettingsData.frameRounding : windowRadius;
    }
    readonly property color connectedSurfaceColor: {
        if (typeof SettingsData === "undefined")
            return withAlpha(hostSurface, popupTransparency);
        return isConnectedEffect ? frameSurfaceColor : withAlpha(hostSurface, popupTransparency);
    }
    readonly property color frameSurfaceColor: typeof SettingsData === "undefined" ? withAlpha(hostSurface, popupTransparency) : withAlpha(SettingsData.frameSurfaceBase, SettingsData.frameSurfaceOpacity)
    readonly property real connectedSurfaceRadius: isConnectedEffect ? connectedCornerRadius : windowRadius
    readonly property bool connectedSurfaceBlurEnabled: (typeof SettingsData === "undefined") ? true : (!isConnectedEffect || SettingsData.frameBlurEnabled)
    readonly property real effectScaleCollapsed: AnimVariants.effectScaleCollapsed
    readonly property real effectAnimOffset: AnimVariants.effectAnimOffset
    function variantDuration(baseDuration, entering) {
        return AnimVariants.variantDuration(baseDuration, entering);
    }
    function variantExitCleanupPadding() {
        return AnimVariants.variantExitCleanupPadding();
    }
    function variantCloseInterval(baseDuration) {
        return AnimVariants.variantCloseInterval(baseDuration);
    }

    readonly property var expressiveDurations: {
        if (typeof SettingsData === "undefined") {
            return {
                "fast": 200,
                "normal": 400,
                "large": 600,
                "extraLarge": 1000,
                "expressiveFastSpatial": 350,
                "expressiveDefaultSpatial": 500,
                "expressiveSlowSpatial": 650,
                "expressiveFastEffects": 150,
                "expressiveEffects": 200,
                "expressiveSlowEffects": 300
            };
        }

        const baseDuration = currentAnimationBaseDuration;
        return {
            "fast": baseDuration * 0.4,
            "normal": baseDuration * 0.8,
            "large": baseDuration * 1.2,
            "extraLarge": baseDuration * 2.0,
            "expressiveFastSpatial": baseDuration * 0.7,
            "expressiveDefaultSpatial": baseDuration,
            "expressiveSlowSpatial": baseDuration * 1.3,
            "expressiveFastEffects": baseDuration * 0.3,
            "expressiveEffects": baseDuration * 0.4,
            "expressiveSlowEffects": baseDuration * 0.6
        };
    }

    readonly property real morphLayerEpsilon: 0.002

    readonly property var springSpecs: {
        "expressive": [560, 37],
        "fast": [220, 23],
        "default": [300, 24],
        "fastSpatial": [800, 2 * 0.6 * Math.sqrt(800)],
        "defaultSpatial": [380, 2 * 0.8 * Math.sqrt(380)],
        "slowSpatial": [200, 2 * 0.8 * Math.sqrt(200)],
        "fastEffects": [3800, 2 * Math.sqrt(3800)],
        "defaultEffects": [1600, 2 * Math.sqrt(1600)],
        "slowEffects": [800, 2 * Math.sqrt(800)]
    }

    // Damping multipliers for the user-facing spring bounce setting:
    // crisp settles without overshoot, playful adds visible bounce.
    readonly property var springDampingScales: [1.22, 1.0, 0.82]

    // Must stay under the 16px shadow motion padding every fluid surface reserves.
    readonly property var fluidOvershootLimits: [0, 4, 10]
    readonly property real fluidOvershootLimit: {
        if (typeof SettingsData === "undefined" || springMotionDisabled)
            return 0;
        return fluidOvershootLimits[Math.round(SettingsData.springBounce)] ?? 4;
    }

    function tunedSpring(spec, baseDuration, bouncy = true) {
        const f = Math.max(0.05, baseDuration / 500);
        const bounce = bouncy && typeof SettingsData !== "undefined" && SettingsData.springBounce >= 0 && SettingsData.springBounce < springDampingScales.length ? springDampingScales[Math.round(SettingsData.springBounce)] : 1;
        return {
            "stiffness": spec[0] / (f * f),
            "damping": spec[1] / f * bounce,
            "mass": 1
        };
    }

    function springPreset(name, baseDuration) {
        return tunedSpring(springSpecs[name] ?? springSpecs["default"], baseDuration, !String(name).endsWith("Effects"));
    }

    readonly property bool springMotionDisabled: currentAnimationBaseDuration <= 0

    readonly property int notificationAnimationBaseDuration: typeof SettingsData !== "undefined" ? SettingsData.notificationAnimationDuration : 200

    readonly property int notificationEnterDuration: Math.round(notificationAnimationBaseDuration * 0.875)
    readonly property int notificationExitDuration: Math.round(notificationAnimationBaseDuration * 0.75)
    readonly property int notificationStackShiftDuration: notificationAnimationBaseDuration
    readonly property int notificationStackStaggerDuration: Math.round(notificationAnimationBaseDuration * 0.5)

    readonly property int notificationExpandDuration: {
        const base = notificationAnimationBaseDuration;
        return base === 0 ? 0 : Math.round(base * 1.0);
    }

    readonly property int notificationCollapseDuration: {
        const base = notificationAnimationBaseDuration;
        return base === 0 ? 0 : Math.round(base * 0.85);
    }

    readonly property int notificationInlineExpandDuration: Math.round(notificationAnimationBaseDuration * 0.925)
    readonly property int notificationInlineCollapseDuration: Math.round(notificationAnimationBaseDuration * 0.75)

    readonly property real notificationExpandedIconSizeNormal: avatarSize
    readonly property real notificationExpandedIconSizeCompact: avatarSize
    readonly property real notificationButtonCornerRadius: pillControls ? cornerRadiusFull : cornerRadiusL
    readonly property real notificationHoverRevealMargin: spacingXL
    readonly property real notificationContentSpacing: spacingXS
    readonly property real notificationCardPadding: spacingM
    readonly property real notificationCardPaddingCompact: spacingS

    readonly property real stateLayerHover: 0.08
    readonly property real stateLayerFocus: 0.1
    readonly property real stateLayerPressed: 0.1
    readonly property real stateLayerDrag: 0.16

    readonly property int popoutAnimationDuration: {
        if (typeof SettingsData === "undefined")
            return 150;
        if (SettingsData.syncComponentAnimationSpeeds)
            return Math.min(currentAnimationBaseDuration, 1000);
        return SettingsData.popoutAnimationDuration;
    }

    readonly property int modalAnimationDuration: {
        if (typeof SettingsData === "undefined")
            return 150;
        if (SettingsData.syncComponentAnimationSpeeds)
            return Math.min(currentAnimationBaseDuration, 1000);
        return SettingsData.modalAnimationDuration;
    }

    readonly property real radiusStrength: typeof SettingsData !== "undefined" ? SettingsData.radiusStrength : 50
    readonly property real fixedRadius: typeof SettingsData !== "undefined" && SettingsData.radiusMode === "fixed" ? SettingsData.fixedRadius : -1
    readonly property real shapeScale: fixedRadius >= 0 ? fixedRadius / Shape.corners.m : Shape.scaleForStrength(radiusStrength)
    readonly property real cornerRadius: cornerRadiusM
    readonly property real cornerRadiusXXS: Shape.radius("xxs", shapeScale, fixedRadius)
    readonly property real cornerRadiusXS: Shape.radius("xs", shapeScale, fixedRadius)
    readonly property real cornerRadiusS: Shape.radius("s", shapeScale, fixedRadius)
    readonly property real cornerRadiusM: Shape.radius("m", shapeScale, fixedRadius)
    readonly property real cornerRadiusL: Shape.radius("l", shapeScale, fixedRadius)
    readonly property real cornerRadiusLIncreased: Shape.radius("lIncreased", shapeScale, fixedRadius)
    readonly property real cornerRadiusXL: Shape.radius("xl", shapeScale, fixedRadius)
    readonly property real cornerRadiusXLIncreased: Shape.radius("xlIncreased", shapeScale, fixedRadius)
    readonly property real cornerRadiusXXL: Shape.radius("xxl", shapeScale, fixedRadius)
    readonly property real cornerRadiusFull: fixedRadius >= 0 ? fixedRadius : (shapeScale > 0 ? 9999 : 0)
    readonly property real cornerRadiusSmall: cornerRadiusS
    readonly property real cornerRadiusLarge: cornerRadiusL
    readonly property int compositorRadiusOverride: {
        if (typeof SettingsData === "undefined")
            return -1;
        if (!CompositorService.supportsLayoutConfig)
            return -1;
        const override = SettingsData[CompositorService.configKey + "LayoutRadiusOverride"];
        return override === undefined ? -1 : override;
    }
    readonly property real windowRadius: compositorRadiusOverride >= 0 ? compositorRadiusOverride : cornerRadiusL

    function scaledRadius(radius, limit) {
        return Shape.scaledRadius(radius, limit, shapeScale, fixedRadius);
    }

    function innerRadius(token) {
        return Shape.innerRadius(token, shapeScale, fixedRadius);
    }

    function fullRadius(width, height) {
        return Shape.fullRadius(width, height, shapeScale, fixedRadius);
    }

    readonly property bool classicStyle: typeof SettingsData !== "undefined" && SettingsData.interfaceStyle === "classic"
    readonly property bool shapeMorph: !classicStyle
    readonly property bool pillControls: !classicStyle

    function buttonRadius(width, height, sizeHeight, pressed, round) {
        return Shape.buttonRadius(width, height, sizeHeight, pressed, round, shapeScale, fixedRadius, shapeMorph, pillControls);
    }

    readonly property int densityLevel: {
        switch (typeof SettingsData !== "undefined" ? SettingsData.density : "") {
        case "spacious":
            return 1;
        case "compact":
            return -1;
        case "dense":
            return -2;
        default:
            return 0;
        }
    }
    // Added by surface metrics and text fields; other shared tokens stay fixed so bar, dock and lock never move.
    readonly property real densityStepS: densityLevel * spacingXS
    readonly property real densityStepM: densityLevel * spacingS
    readonly property real densityStepXS: densityLevel * spacingXXS
    readonly property real groupedListGap: spacingXXS
    readonly property real groupedListInnerRadius: innerRadius("xs")
    readonly property real groupedListOuterRadius: cornerRadiusL

    property string fontFamily: typeof SettingsData !== "undefined" ? resolvedFontFamily(SettingsData.fontFamily) : DCommon.Fonts.sans

    property string monoFontFamily: typeof SettingsData !== "undefined" ? resolvedMonoFontFamily(SettingsData.monoFontFamily) : DCommon.Fonts.mono
    property string displayFontFamily: typeof SettingsData !== "undefined" ? resolvedDisplayFontFamily(SettingsData.displayFontFamily) : DCommon.Fonts.display

    readonly property var fontChoices: [
        {
            "value": "ui",
            "text": I18n.tr("Default")
        },
        {
            "value": "display",
            "text": I18n.tr("Display", "Display font role option")
        }
    ].concat(DCommon.Fonts.bundledFamilies.map(family => ({
                "value": family,
                "text": family
            })))

    function resolvedFontFamily(family) {
        if (family === defaultFontFamily)
            return DCommon.Fonts.sans;
        return family;
    }

    function resolvedMonoFontFamily(family) {
        if (family === defaultMonoFontFamily)
            return DCommon.Fonts.mono;
        return family;
    }

    function resolvedDisplayFontFamily(family) {
        if (family === defaultDisplayFontFamily)
            return DCommon.Fonts.display;
        return family;
    }

    property int fontWeight: typeof SettingsData !== "undefined" ? SettingsData.fontWeight : Font.Normal
    readonly property int fontWeightMedium: shiftedFontWeight(Font.Medium)
    readonly property int fontWeightBold: shiftedFontWeight(Font.Bold)

    function shiftedFontWeight(weight) {
        return Math.max(Font.Thin, Math.min(Font.Black, weight + fontWeight - Font.Normal));
    }

    property real fontScale: typeof SettingsData !== "undefined" ? SettingsData.fontScale : 1.0

    property real spacingXXS: 2
    property real spacingXS: 4
    property real spacingS: 8
    property real spacingM: 12
    property real spacingL: 16
    property real spacingXL: 24
    readonly property real windowInset: spacingM
    property real fontSizeXSmall: Math.round(fontScale * 10)
    property real fontSizeSmall: Math.round(fontScale * 12)
    property real fontSizeMedium: Math.round(fontScale * 14)
    property real fontSizeLarge: Math.round(fontScale * 16)
    property real fontSizeXLarge: Math.round(fontScale * 20)
    property real fontSizeXXLarge: Math.round(fontScale * 28)
    property real fontSizeDisplay: Math.round(fontScale * 36)
    property real fontSizeDisplayLarge: Math.round(fontScale * 57)
    property real barHeight: 48
    property real iconSize: 24
    property real iconSizeSmall: 16
    property real iconSizeLarge: 32
    readonly property real iconSizeMedium: 20
    readonly property int smallBreakpoint: 480
    readonly property int mediumBreakpoint: 768
    readonly property real iconButtonSize: 40
    readonly property real minimumTouchTargetSize: 48
    readonly property real listItemHeight: 56
    readonly property real listItemTwoLineHeight: 72
    readonly property real avatarSize: 36
    readonly property real sliderTrackHeight: 16
    readonly property real sliderHandleWidth: 4
    readonly property real sliderHandleWidthPressed: shapeMorph ? 2 : sliderHandleWidth
    readonly property real sliderHandleHeight: 28
    readonly property real sliderHandleGap: 6
    readonly property real sliderTrackHeightS: classicStyle ? sliderTrackHeight : 24
    readonly property real sliderHandleHeightS: classicStyle ? sliderHandleHeight : 36
    readonly property real sliderTrackHeightM: 40
    readonly property real sliderHandleHeightM: 52
    readonly property real sliderTrackHeightL: 56
    readonly property real sliderHandleHeightL: 68
    readonly property real sliderTrackHeightXL: 96
    readonly property real sliderHandleHeightXL: 108
    readonly property real switchTrackWidth: 52
    readonly property real switchTrackHeight: 32
    readonly property real switchOutlineWidth: 2
    readonly property real switchThumbUnselected: 16
    readonly property real switchThumbSelected: 24
    readonly property real switchThumbPressed: 28
    readonly property real sliderStopSize: 4
    readonly property real sliderTickSize: 3
    readonly property real menuItemHeight: 40
    readonly property real outlineWidth: 1
    readonly property real outlineWidthFocused: 2
    readonly property real dividerWidth: 1
    readonly property real focusRingWidth: SettingsData.focusRingEnabled ? SettingsData.focusRingWidth : 0
    readonly property real focusRingOffset: 3
    readonly property color focusRingColor: mainPalette.focusRingColor
    readonly property color lockScreenContentColor: mainPalette.lockScreenContentColor
    readonly property real lockScreenScrimAlpha: 0.4
    readonly property real lockScreenBlur: 0.8
    readonly property int lockScreenBlurMax: 32
    readonly property color screenOffColor: mainPalette.screenOffColor
    readonly property real scrimAlpha: 0.55
    readonly property color scrimColor: mainPalette.scrimColor
    readonly property color backdropColor: mainPalette.backdropColor
    readonly property real buttonHeightXXS: 28
    readonly property real buttonHeightXS: 32
    readonly property real buttonHeightS: 40
    readonly property real buttonHeightM: 56
    readonly property real buttonMinWidth: 58
    readonly property real pressScale: 0.98
    readonly property real iconEnterScale: 0.6
    readonly property real osdHeight: 60
    readonly property real osdLevelWidth: 264
    readonly property real osdLevelVerticalHeight: 352
    readonly property real osdMediaWidth: 308
    readonly property real dialogMaxWidth: 560
    readonly property real bottomSheetHandleWidth: 36
    readonly property real bottomSheetHandleHeight: 4
    readonly property real popupEnterScale: 0.92
    readonly property real fabEnterScale: 0.2
    readonly property real pendingOpacity: 0.6
    readonly property real spinnerStrokeWidth: 2
    readonly property real tabMinWidth: 64
    readonly property real tabIndicatorHeight: 3
    readonly property real navigationHeight: 64
    readonly property real navigationRailWidth: 96
    readonly property real navigationItemMinWidth: 80
    readonly property real navigationIndicatorWidth: 56
    readonly property real navigationIndicatorHeight: 32
    readonly property real navigationVerticalPadding: 6
    readonly property real tabIndicatorMinWidth: 24
    readonly property real tabIndicatorInset: 2
    readonly property real launcherTileSize: 120
    readonly property real launcherImageRatio: 0.75
    readonly property int launcherMaxVisibleRows: 8
    readonly property real launcherWidthMicro: 500
    readonly property real launcherWidthDefault: 620
    readonly property real launcherWidthWide: 720
    readonly property real launcherWidthLarge: 860
    readonly property real launcherHeightDefault: 600
    readonly property real launcherScreenMargin: 100

    readonly property real fieldDefaultWidth: 200
    readonly property real fieldHeight: Math.round(fontSizeMedium * 3) + densityStepS
    readonly property real fieldHeightLarge: 48 + densityStepS
    readonly property real outlinedFieldLabelLineHeight: 16
    readonly property real textEditHeight: Math.round(fontSizeMedium * 8)
    readonly property real tooltipMaxWidth: 300
    readonly property int tooltipDelay: 400
    readonly property real tooltipEnterScale: 0.8
    readonly property real scrollbarThickness: 6
    readonly property real scrollbarGap: spacingXS
    readonly property int scrollbarHideDelay: 1200
    readonly property real menuMaxHeight: 400
    readonly property real clockFaceSize: 256
    readonly property real clockOuterRingRatio: 101 / clockFaceSize
    readonly property real clockInnerRingRatio: 69 / clockFaceSize
    readonly property real clockHandWidth: 2
    readonly property real clockHandleSize: 48
    readonly property real clockCenterSize: 8
    readonly property int clockSwitchDelay: 100
    readonly property real chipIconSize: 18
    readonly property real buttonGroupExpandRatio: 0.15
    readonly property real wallpaperBlur: 0.8
    readonly property int wallpaperBlurMax: 75
    readonly property color contrastDark: "#000000"
    readonly property color contrastLight: "#ffffff"

    property real panelTransparency: 0.85
    property real popupTransparency: {
        if (typeof SettingsData === "undefined")
            return 1.0;
        return SettingsData.popupTransparency !== undefined ? SettingsData.popupTransparency : 1.0;
    }

    function screenTransition() {
        screenTransitionNeeded();
    }

    function switchTheme(themeName, savePrefs = true, enableTransition = true) {
        if (enableTransition) {
            screenTransition();
            themeTransitionTimer.themeName = themeName;
            themeTransitionTimer.savePrefs = savePrefs;
            themeTransitionTimer.restart();
            return;
        }

        if (themeName === dynamic) {
            currentTheme = dynamic;
            if (currentThemeCategory !== "registry")
                currentThemeCategory = dynamic;
        } else if (themeName === custom) {
            currentTheme = custom;
            if (currentThemeCategory !== "registry")
                currentThemeCategory = custom;
            if (typeof SettingsData !== "undefined" && SettingsData.customThemeFile) {
                loadCustomThemeFromFile(SettingsData.customThemeFile);
            }
        } else if (themeName === "" && currentThemeCategory === "registry") {
            // Registry category selected but no theme chosen yet
        } else {
            currentTheme = themeName;
            if (currentThemeCategory !== "registry") {
                currentThemeCategory = "generic";
            }
        }
        if (savePrefs && typeof SettingsData !== "undefined") {
            SettingsData.set("currentThemeCategory", currentThemeCategory);
            SettingsData.set("currentThemeName", currentTheme);
        }

        generateSystemThemesFromCurrentTheme();
    }

    function setLightMode(light, savePrefs = true, enableTransition = false) {
        if (typeof SettingsData !== "undefined" && SettingsData.matugenSmartMode) {
            SettingsData.matugenSmartMode = false;
            SettingsData.saveSettings();
        }

        if (enableTransition) {
            screenTransition();
            lightModeTransitionTimer.lightMode = light;
            lightModeTransitionTimer.savePrefs = savePrefs;
            lightModeTransitionTimer.restart();
            return;
        }

        if (savePrefs && typeof SessionData !== "undefined") {
            SessionData.setLightMode(light);
        }

        if (typeof SettingsData !== "undefined") {
            SettingsData.updateCosmicThemeMode(light);
        }
        generateSystemThemesFromCurrentTheme();
    }

    function toggleLightMode(savePrefs = true) {
        setLightMode(!isLightMode, savePrefs, true);
    }

    function getThemeColors(themeName) {
        if (themeName === "custom" && customThemeData) {
            return customThemeData;
        }
        return StockThemes.getThemeByName(themeName, isLightMode);
    }

    function switchThemeCategory(category, defaultTheme) {
        screenTransition();
        themeCategoryTransitionTimer.category = category;
        themeCategoryTransitionTimer.defaultTheme = defaultTheme;
        themeCategoryTransitionTimer.restart();
    }

    function loadCustomTheme(themeData) {
        customThemeRawData = themeData;
        customThemeData = resolveCustomTheme(themeData, isLightMode ? "light" : "dark");
        generateSystemThemesFromCurrentTheme();
    }

    function resolveCustomTheme(themeData, colorMode) {
        if (!themeData)
            return StockThemes.getThemeByName("purple", colorMode === "light");

        var baseColors = {};
        if (themeData.dark || themeData.light) {
            baseColors = themeData[colorMode] || themeData.dark || themeData.light || {};
        } else {
            baseColors = themeData;
        }

        if (themeData.variants) {
            const themeId = themeData.id || "";

            if (themeData.variants.type === "multi" && themeData.variants.flavors && themeData.variants.accents) {
                const defaults = themeData.variants.defaults || {};
                const modeDefaults = defaults[colorMode] || defaults.dark || {};
                const stored = typeof SettingsData !== "undefined" ? SettingsData.getRegistryThemeMultiVariant(themeId, modeDefaults, colorMode) : modeDefaults;
                var flavorId = stored.flavor || modeDefaults.flavor || "";
                const accentId = stored.accent || modeDefaults.accent || "";
                var flavor = findVariant(themeData.variants.flavors, flavorId);
                if (flavor) {
                    const hasCurrentModeColors = flavor[colorMode] && (flavor[colorMode].primary || flavor[colorMode].surface);
                    if (!hasCurrentModeColors) {
                        flavorId = modeDefaults.flavor || "";
                        flavor = findVariant(themeData.variants.flavors, flavorId);
                    }
                }
                const accent = findAccent(themeData.variants.accents, accentId);
                if (flavor) {
                    const flavorColors = flavor[colorMode] || flavor.dark || flavor.light || {};
                    baseColors = mergeColors(baseColors, flavorColors);
                }
                if (accent && flavor) {
                    const accentColors = accent[flavor.id] || {};
                    baseColors = mergeColors(baseColors, accentColors);
                }
                return baseColors;
            }

            if (themeData.variants.options && themeData.variants.options.length > 0) {
                const selectedVariantId = typeof SettingsData !== "undefined" ? SettingsData.getRegistryThemeVariant(themeId, themeData.variants.default) : themeData.variants.default;
                const variant = findVariant(themeData.variants.options, selectedVariantId);
                if (variant) {
                    const variantColors = variant[colorMode] || variant.dark || variant.light || {};
                    return mergeColors(baseColors, variantColors);
                }
            }
        }

        return baseColors;
    }

    function findVariant(options, variantId) {
        if (!variantId || !options)
            return null;
        for (var i = 0; i < options.length; i++) {
            if (options[i].id === variantId)
                return options[i];
        }
        return options[0] || null;
    }

    function findAccent(accents, accentId) {
        if (!accentId || !accents)
            return null;
        for (var i = 0; i < accents.length; i++) {
            if (accents[i].id === accentId)
                return accents[i];
        }
        return accents[0] || null;
    }

    function mergeColors(base, overlay) {
        var result = JSON.parse(JSON.stringify(base));
        for (var key in overlay) {
            if (overlay[key])
                result[key] = overlay[key];
        }
        return result;
    }

    function loadCustomThemeFromFile(filePath) {
        customThemeFileView.path = Paths.expandTilde(filePath);
    }

    function reloadCustomThemeVariant() {
        if (currentTheme !== "custom" || !customThemeRawData)
            return;
        loadCustomTheme(customThemeRawData);
    }

    property alias availableThemeNames: root._availableThemeNames
    readonly property var _availableThemeNames: StockThemes.getAllThemeNames()
    property string currentThemeName: currentTheme

    property real notepadTransparency: SettingsData.notepadTransparencyOverride >= 0 ? SettingsData.notepadTransparencyOverride : floatingWindowTransparency

    property bool widgetBackgroundHasAlpha: {
        const colorMode = typeof SettingsData !== "undefined" ? SettingsData.widgetBackgroundColor : "default";
        return colorMode === "sth" || colorMode === "custom";
    }

    function safeColor(value, fallback) {
        return mainPalette.safeColor(value, fallback);
    }

    readonly property color widgetBackgroundCustomBaseColor: mainPalette.widgetBackgroundCustomBaseColor
    readonly property real widgetBackgroundCustomStrength: mainPalette.widgetBackgroundCustomStrength
    property var widgetBaseBackgroundColor: mainPalette.widgetBaseBackgroundColor
    property color widgetBaseHoverColor: mainPalette.widgetBaseHoverColor
    property color widgetIconColor: mainPalette.widgetIconColor
    property color widgetInactiveIconColor: mainPalette.widgetInactiveIconColor
    property color widgetTextColor: mainPalette.widgetTextColor

    function barIconSize(barThickness, offset, maximizeIcon, iconScale) {
        const defaultOffset = offset !== undefined ? offset : -6;
        const size = (maximizeIcon ?? false) ? iconSizeLarge : iconSize;
        const s = iconScale !== undefined ? iconScale : 1.0;

        return 2 * Math.round((barThickness / 48) * (size + defaultOffset) * s / 2);
    }

    function barTextSize(barThickness, fontScale, maximizeText) {
        const scale = barThickness / 48;
        const dankBarScale = fontScale !== undefined ? fontScale : 1.0;
        const maximized = maximizeText ?? false;
        if (scale <= 0.75)
            return Math.round((maximized ? fontSizeMedium : fontSizeSmall * 0.9) * dankBarScale);
        if (scale >= 1.25)
            return Math.round((maximized ? fontSizeXLarge : fontSizeMedium) * dankBarScale);
        return Math.round((maximized ? fontSizeLarge : fontSizeSmall) * dankBarScale);
    }

    // !TODO: plugin API only (dms-plugins DankKDEConnect); fold into a parametrized BatteryService ladder and drop from Theme
    function getBatteryIcon(level, isCharging, batteryAvailable) {
        if (!batteryAvailable)
            return "battery_std";

        if (isCharging) {
            if (level >= 90)
                return "battery_charging_full";
            if (level >= 80)
                return "battery_charging_90";
            if (level >= 60)
                return "battery_charging_80";
            if (level >= 50)
                return "battery_charging_60";
            if (level >= 30)
                return "battery_charging_50";
            if (level >= 20)
                return "battery_charging_30";
            return "battery_charging_20";
        } else {
            if (level >= 95)
                return "battery_full";
            if (level >= 85)
                return "battery_6_bar";
            if (level >= 70)
                return "battery_5_bar";
            if (level >= 55)
                return "battery_4_bar";
            if (level >= 40)
                return "battery_3_bar";
            if (level >= 25)
                return "battery_2_bar";
            if (level >= 10)
                return "battery_1_bar";
            return "battery_alert";
        }
    }

    function getPowerProfileIcon(profile) {
        switch (profile) {
        case 0:
            return "battery_saver";
        case 1:
            return "battery_std";
        case 2:
            return "flash_on";
        default:
            return "settings";
        }
    }

    function getPowerProfileLabel(profile) {
        switch (profile) {
        case 0:
            return I18n.tr("Power Saver", "power profile option");
        case 1:
            return I18n.tr("Balanced", "power profile option");
        case 2:
            return I18n.tr("Performance", "power profile option");
        default:
            return I18n.tr("Unknown", "power profile option");
        }
    }

    function onLightModeChanged() {
        if (currentTheme === "custom" && customThemeFileView.path) {
            customThemeFileView.reload();
        }
    }

    function setDesiredTheme(kind, value, isLight, iconTheme, matugenType, stockColors) {
        if (!matugenAvailable) {
            log.warn("matugen not available or disabled - cannot set system theme");
            return;
        }

        if (workerRunning) {
            log.info("Worker already running, queueing request");
            pendingThemeRequest = {
                kind,
                value,
                isLight,
                iconTheme,
                matugenType,
                stockColors
            };
            return;
        }

        const desired = {
            "kind": kind,
            "value": value,
            "mode": (typeof SettingsData !== "undefined" && SettingsData.matugenSmartMode && kind === "image" && !stockColors) ? "smart" : (isLight ? "light" : "dark"),
            "iconTheme": iconTheme || "System Default",
            "matugenType": matugenType || "scheme-tonal-spot",
            "runUserTemplates": (typeof SettingsData !== "undefined") ? SettingsData.runUserMatugenTemplates : true
        };

        const args = [Proc.dmsBin, "matugen", "queue", "--state-dir", stateDir, "--shell-dir", shellDir, "--config-dir", configDir, "--kind", desired.kind, "--value", desired.value, "--mode", desired.mode, "--icon-theme", desired.iconTheme, "--matugen-type", desired.matugenType,];

        if (!desired.runUserTemplates) {
            args.push("--run-user-templates=false");
        }
        if (stockColors) {
            args.push("--stock-colors", JSON.stringify(stockColors));
        }
        if (typeof SettingsData !== "undefined" && SettingsData.syncModeWithPortal) {
            args.push("--sync-mode-with-portal");
        }
        if (typeof SettingsData !== "undefined" && SettingsData.terminalsAlwaysDark) {
            args.push("--terminals-always-dark");
        }
        if (typeof SettingsData !== "undefined" && SettingsData.terminalOpacity < 100) {
            args.push("--terminal-opacity", SettingsData.terminalOpacity.toString());
        }
        if (typeof SettingsData !== "undefined" && SettingsData.terminalPalette !== "default") {
            args.push("--terminal-palette", SettingsData.terminalPalette);
        }
        if (typeof SettingsData !== "undefined" && SettingsData.matugenContrast !== 0) {
            args.push("--contrast", SettingsData.matugenContrast.toString());
        }
        // Only sent when it would change something. A shell newer than the dms
        // binary is a supported setup (DMS_SHELL_DIR / -c), and an older binary
        // exits with "unknown flag: --source-mode" rather than ignoring it, so
        // the default must not put the flag on the command line at all.
        const seedColor = (typeof SettingsData !== "undefined" && !stockColors) ? SettingsData.matugenSeedColor : "";
        if (seedColor) {
            args.push("--seed-color", seedColor);
        } else if (typeof SettingsData !== "undefined" && SettingsData.matugenSourceMode && SettingsData.matugenSourceMode !== "dominant") {
            args.push("--source-mode", SettingsData.matugenSourceMode);
        }
        if (typeof SettingsData !== "undefined" && !stockColors && SettingsData.matugenSpec !== "2021") {
            args.push("--spec", SettingsData.matugenSpec);
        }

        if (typeof SettingsData !== "undefined") {
            const skipTemplates = [];
            if (!SettingsData.runDmsMatugenTemplates) {
                skipTemplates.push("gtk", "nvim", "niri", "qt5ct", "qt6ct", "qtengine", "fcitx5", "firefox", "pywalfox", "zenbrowser", "vesktop", "vencord", "equibop", "ghostty", "kitty", "foot", "alacritty", "wezterm", "dgop", "kcolorscheme", "vscode", "emacs", "zed");
            } else {
                if (!SettingsData.matugenTemplateGtk)
                    skipTemplates.push("gtk");
                if (!SettingsData.matugenTemplateNiri)
                    skipTemplates.push("niri");
                if (!SettingsData.matugenTemplateHyprland)
                    skipTemplates.push("hyprland");
                if (!SettingsData.matugenTemplateMangowc)
                    skipTemplates.push("mangowc");
                if (!SettingsData.matugenTemplateQt5ct)
                    skipTemplates.push("qt5ct");
                if (!SettingsData.matugenTemplateQt6ct)
                    skipTemplates.push("qt6ct");
                if (!SettingsData.matugenTemplateQtengine)
                    skipTemplates.push("qtengine");
                if (!SettingsData.matugenTemplateFcitx5)
                    skipTemplates.push("fcitx5");
                if (!SettingsData.matugenTemplateFirefox)
                    skipTemplates.push("firefox");
                if (!SettingsData.matugenTemplatePywalfox)
                    skipTemplates.push("pywalfox");
                if (!SettingsData.matugenTemplateZenBrowser)
                    skipTemplates.push("zenbrowser");
                if (!SettingsData.matugenTemplateVesktop)
                    skipTemplates.push("vesktop");
                if (!SettingsData.matugenTemplateVencord)
                    skipTemplates.push("vencord");
                if (!SettingsData.matugenTemplateEquibop)
                    skipTemplates.push("equibop");
                if (!SettingsData.matugenTemplateGhostty)
                    skipTemplates.push("ghostty");
                if (!SettingsData.matugenTemplateKitty)
                    skipTemplates.push("kitty");
                if (!SettingsData.matugenTemplateFoot)
                    skipTemplates.push("foot");
                if (!SettingsData.matugenTemplateNeovim)
                    skipTemplates.push("nvim");
                if (!SettingsData.matugenTemplateAlacritty)
                    skipTemplates.push("alacritty");
                if (!SettingsData.matugenTemplateWezterm)
                    skipTemplates.push("wezterm");
                if (!SettingsData.matugenTemplateDgop)
                    skipTemplates.push("dgop");
                if (!SettingsData.matugenTemplateKcolorscheme)
                    skipTemplates.push("kcolorscheme");
                if (!SettingsData.matugenTemplateVscode)
                    skipTemplates.push("vscode");
                if (!SettingsData.matugenTemplateEmacs)
                    skipTemplates.push("emacs");
                if (!SettingsData.matugenTemplateZed)
                    skipTemplates.push("zed");
            }
            if (skipTemplates.length > 0) {
                args.push("--skip-templates", skipTemplates.join(","));
            }
        }

        const runKey = Qt.md5(JSON.stringify(args));
        const startupRun = !_matugenRunKey && typeof SettingsData !== "undefined" && SettingsData.generateThemeAtStartup;
        if (!startupRun && !colorsFileLoadFailed && runKey === CacheData.matugenAppliedKey) {
            log.info("Theme inputs unchanged since the last run, skipping generation");
            return;
        }

        log.info("Setting desired theme -", kind, "mode:", isLight ? "light" : "dark", stockColors ? "(stock colors)" : "(dynamic)");
        themeGenerationStarting();

        log.debug("Starting matugen worker");
        workerRunning = true;
        _matugenRunKey = runKey;
        _lastGenerateMs = Date.now();
        _workerStderr = [];
        _workerStderrUsage = false;
        systemThemeGenerator.command = args;
        systemThemeGenerator.running = true;
    }

    // an older dms rejecting a newer flag prints cobra usage after the error line, which must stay in view
    function _recordWorkerStderr(line) {
        const text = line.replace(/\x1b\[[0-9;]*[a-zA-Z]/g, "").replace(/^\s*(FATAL|ERROR|WARN|INFO|DEBUG)\s+\S+:\s*/, "").replace(/^Theme generation failed:\s*/, "").trim();
        if (!text || _workerStderrUsage || /^(Backtrace omitted|Run with RUST_BACKTRACE)/.test(text))
            return;
        if (text === "Usage:") {
            _workerStderrUsage = true;
            return;
        }
        _workerStderr = _workerStderr.concat(text).slice(-_workerStderrKeep);
    }

    function _shellQuote(arg) {
        return /^[\w@%+=:,.\/-]+$/.test(arg) ? arg : "'" + arg.replace(/'/g, "'\\''") + "'";
    }

    function _workerReproduceCommand() {
        const args = systemThemeGenerator.command.slice();
        const queueAt = args.indexOf("queue");
        if (queueAt > 0)
            args[queueAt] = "generate";
        return args.map(_shellQuote).join(" ");
    }

    function _reportWorkerFailure(message) {
        const details = _workerStderr.concat(themeTroubleshootingUrl).join("\n");
        if (typeof ToastService !== "undefined")
            ToastService.showError(message, details, _workerReproduceCommand(), "theme-worker");
        log.warn(message);
    }

    function _workerStartFailed() {
        if (!workerRunning || systemThemeGenerator.running)
            return;
        workerRunning = false;
        pendingThemeRequest = null;
        if (CacheData.matugenAppliedKey !== "")
            CacheData.set("matugenAppliedKey", "");
        _reportWorkerFailure(I18n.tr("Theme worker failed to start", "error toast, the dms binary could not be launched"));
        root.matugenCompleted((typeof SessionData !== "undefined" && SessionData.isLightMode) ? "light" : "dark", "error");
    }

    // The frame arrived, or it never will (extraction failed, no ffmpeg) and the seed color takes over.
    function _resumeThemeAfterFrame() {
        if (_themeAwaitsFrame && (wallpaperImagePath || !wallpaperFramePending))
            generateSystemThemesFromCurrentTheme();
    }

    onWallpaperImagePathChanged: _resumeThemeAfterFrame()
    onWallpaperFramePendingChanged: _resumeThemeAfterFrame()

    function generateSystemThemesFromCurrentTheme() {
        if (!matugenAvailable)
            return;

        _pendingGenerateParams = true;
        _themeGenerateDebounce.restart();
    }

    function _executeThemeGeneration() {
        if (!_pendingGenerateParams)
            return;
        _pendingGenerateParams = null;

        const isLight = (typeof SessionData !== "undefined" && SessionData.isLightMode);
        const iconTheme = (typeof SettingsData !== "undefined" && SettingsData.iconTheme) ? SettingsData.iconTheme : "System Default";

        if (currentTheme === dynamic) {
            _themeAwaitsFrame = !wallpaperImagePath && wallpaperFramePending;
            if (_themeAwaitsFrame)
                return;
            const selectedMatugenType = SettingsData.matugenScheme || "scheme-tonal-spot";
            const source = wallpaperImagePath || SettingsData.matugenSeedColor || materialWallpaperSeed;
            const kind = source.startsWith("#") ? "hex" : "image";
            setDesiredTheme(kind, source, isLight, iconTheme, selectedMatugenType, null);
            return;
        }

        let darkTheme, lightTheme;
        if (currentTheme === "custom") {
            if (customThemeRawData && (customThemeRawData.dark || customThemeRawData.light)) {
                darkTheme = customThemeRawData.dark || customThemeRawData.light;
                lightTheme = customThemeRawData.light || customThemeRawData.dark;

                if (customThemeRawData.variants) {
                    const themeId = customThemeRawData.id || "";

                    if (customThemeRawData.variants.type === "multi" && customThemeRawData.variants.flavors && customThemeRawData.variants.accents) {
                        const defaults = customThemeRawData.variants.defaults || {};
                        const darkDefaults = defaults.dark || {};
                        const lightDefaults = defaults.light || defaults.dark || {};
                        const storedDark = typeof SettingsData !== "undefined" ? SettingsData.getRegistryThemeMultiVariant(themeId, darkDefaults, "dark") : darkDefaults;
                        const storedLight = typeof SettingsData !== "undefined" ? SettingsData.getRegistryThemeMultiVariant(themeId, lightDefaults, "light") : lightDefaults;
                        const darkFlavorId = storedDark.flavor || darkDefaults.flavor || "";
                        const lightFlavorId = storedLight.flavor || lightDefaults.flavor || "";
                        const darkAccentId = storedDark.accent || darkDefaults.accent || "";
                        const lightAccentId = storedLight.accent || lightDefaults.accent || "";
                        const darkFlavor = findVariant(customThemeRawData.variants.flavors, darkFlavorId);
                        const lightFlavor = findVariant(customThemeRawData.variants.flavors, lightFlavorId);
                        const darkAccent = findAccent(customThemeRawData.variants.accents, darkAccentId);
                        const lightAccent = findAccent(customThemeRawData.variants.accents, lightAccentId);
                        if (darkFlavor) {
                            darkTheme = mergeColors(darkTheme, darkFlavor.dark || {});
                            if (darkAccent)
                                darkTheme = mergeColors(darkTheme, darkAccent[darkFlavor.id] || {});
                        }
                        if (lightFlavor) {
                            lightTheme = mergeColors(lightTheme, lightFlavor.light || {});
                            if (lightAccent)
                                lightTheme = mergeColors(lightTheme, lightAccent[lightFlavor.id] || {});
                        }
                    } else if (customThemeRawData.variants.options) {
                        const selectedVariantId = typeof SettingsData !== "undefined" ? SettingsData.getRegistryThemeVariant(themeId, customThemeRawData.variants.default) : customThemeRawData.variants.default;
                        const variant = findVariant(customThemeRawData.variants.options, selectedVariantId);
                        if (variant) {
                            darkTheme = mergeColors(darkTheme, variant.dark || {});
                            lightTheme = mergeColors(lightTheme, variant.light || {});
                        }
                    }
                }
            } else {
                darkTheme = customThemeData;
                lightTheme = customThemeData;
            }
        } else {
            darkTheme = StockThemes.getThemeByName(currentTheme, false);
            lightTheme = StockThemes.getThemeByName(currentTheme, true);
        }

        if (!darkTheme || !darkTheme.primary) {
            log.warn("Theme data not available for:", currentTheme);
            return;
        }

        const stockColors = buildMatugenColorsFromTheme(darkTheme, lightTheme);
        const themeData = isLight ? lightTheme : darkTheme;
        setDesiredTheme("hex", themeData.primary, isLight, iconTheme, themeData.matugen_type, stockColors);
    }

    function buildMatugenColorsFromTheme(darkTheme, lightTheme) {
        const colors = {};
        const isLight = SessionData !== "undefined" && SessionData.isLightMode;

        function addColor(matugenKey, darkVal, lightVal) {
            if (!darkVal && !lightVal)
                return;
            colors[matugenKey] = {
                "dark": {
                    "color": String(darkVal || lightVal)
                },
                "light": {
                    "color": String(lightVal || darkVal)
                },
                "default": {
                    "color": String((isLight && lightVal) ? lightVal : darkVal)
                }
            };
        }

        function get(theme, key, fallback) {
            return theme[key] || fallback;
        }

        function onContainer(theme, container, explicit) {
            if (explicit)
                return explicit;
            if (!container || !theme.surfaceText || !theme.surface)
                return theme.surfaceText;
            return Contrast.readableOn(Qt.color(container), [Qt.color(theme.surfaceText), Qt.color(theme.surface), contrastLight, contrastDark]).toString();
        }

        addColor("primary", darkTheme.primary, lightTheme.primary);
        addColor("on_primary", darkTheme.primaryText, lightTheme.primaryText);
        addColor("primary_container", darkTheme.primaryContainer, lightTheme.primaryContainer);
        addColor("on_primary_container", onContainer(darkTheme, darkTheme.primaryContainer, darkTheme.onPrimaryContainer || darkTheme.primaryContainerText), onContainer(lightTheme, lightTheme.primaryContainer, lightTheme.onPrimaryContainer || lightTheme.primaryContainerText));
        addColor("secondary", darkTheme.secondary, lightTheme.secondary);
        addColor("on_secondary", darkTheme.secondaryText || darkTheme.primaryText, lightTheme.secondaryText || lightTheme.primaryText);
        addColor("secondary_container", darkTheme.secondaryContainer || darkTheme.surfaceContainerHigh, lightTheme.secondaryContainer || lightTheme.surfaceContainerHigh);
        addColor("on_secondary_container", onContainer(darkTheme, darkTheme.secondaryContainer, darkTheme.onSecondaryContainer || darkTheme.secondaryContainerText), onContainer(lightTheme, lightTheme.secondaryContainer, lightTheme.onSecondaryContainer || lightTheme.secondaryContainerText));
        addColor("tertiary", darkTheme.tertiary || darkTheme.secondary, lightTheme.tertiary || lightTheme.secondary);
        addColor("on_tertiary", darkTheme.tertiaryText || darkTheme.secondaryText || darkTheme.primaryText, lightTheme.tertiaryText || lightTheme.secondaryText || lightTheme.primaryText);
        addColor("tertiary_container", darkTheme.tertiaryContainer || darkTheme.secondaryContainer || darkTheme.surfaceContainerHigh, lightTheme.tertiaryContainer || lightTheme.secondaryContainer || lightTheme.surfaceContainerHigh);
        addColor("on_tertiary_container", onContainer(darkTheme, darkTheme.tertiaryContainer, darkTheme.onTertiaryContainer || darkTheme.tertiaryContainerText), onContainer(lightTheme, lightTheme.tertiaryContainer, lightTheme.onTertiaryContainer || lightTheme.tertiaryContainerText));
        addColor("error", darkTheme.error || "#F2B8B5", lightTheme.error || "#B3261E");
        addColor("on_error", darkTheme.errorText || "#601410", lightTheme.errorText || "#FFFFFF");
        addColor("error_container", darkTheme.errorContainer || "#8C1D18", lightTheme.errorContainer || "#F9DEDC");
        addColor("on_error_container", darkTheme.errorContainerText || "#F9DEDC", lightTheme.errorContainerText || "#410E0B");
        addColor("surface", darkTheme.surface, lightTheme.surface);
        addColor("on_surface", darkTheme.surfaceText, lightTheme.surfaceText);
        addColor("surface_variant", darkTheme.surfaceVariant, lightTheme.surfaceVariant);
        addColor("on_surface_variant", darkTheme.surfaceVariantText, lightTheme.surfaceVariantText);
        addColor("surface_tint", darkTheme.surfaceTint, lightTheme.surfaceTint);
        addColor("background", darkTheme.background, lightTheme.background);
        addColor("on_background", darkTheme.backgroundText, lightTheme.backgroundText);
        addColor("outline", darkTheme.outline, lightTheme.outline);
        addColor("outline_variant", darkTheme.outlineVariant || darkTheme.surfaceVariant, lightTheme.outlineVariant || lightTheme.surfaceVariant);
        addColor("surface_container", darkTheme.surfaceContainer, lightTheme.surfaceContainer);
        addColor("surface_container_high", darkTheme.surfaceContainerHigh, lightTheme.surfaceContainerHigh);
        addColor("surface_container_highest", darkTheme.surfaceContainerHighest || darkTheme.surfaceContainerHigh, lightTheme.surfaceContainerHighest || lightTheme.surfaceContainerHigh);
        addColor("surface_container_low", darkTheme.surfaceContainerLow || darkTheme.surface, lightTheme.surfaceContainerLow || lightTheme.surface);
        addColor("surface_container_lowest", darkTheme.surfaceContainerLowest || darkTheme.background, lightTheme.surfaceContainerLowest || lightTheme.background);
        addColor("surface_bright", darkTheme.surfaceBright || darkTheme.surfaceContainerHighest || darkTheme.surfaceContainerHigh, lightTheme.surfaceBright || lightTheme.surface);
        addColor("surface_dim", darkTheme.surfaceDim || darkTheme.background, lightTheme.surfaceDim || lightTheme.surfaceContainer);
        addColor("inverse_surface", darkTheme.inverseSurface || lightTheme.surface, lightTheme.inverseSurface || darkTheme.surface);
        addColor("inverse_on_surface", darkTheme.inverseOnSurface || lightTheme.surfaceText, lightTheme.inverseOnSurface || darkTheme.surfaceText);
        addColor("inverse_primary", darkTheme.inversePrimary || lightTheme.primary, lightTheme.inversePrimary || darkTheme.primary);
        addColor("scrim", darkTheme.scrim || "#000000", lightTheme.scrim || "#000000");
        addColor("shadow", darkTheme.shadow || "#000000", lightTheme.shadow || "#000000");
        addColor("source_color", darkTheme.primary, lightTheme.primary);
        addColor("primary_fixed", darkTheme.primaryFixed || darkTheme.primaryContainer, lightTheme.primaryFixed || lightTheme.primaryContainer);
        addColor("primary_fixed_dim", darkTheme.primaryFixedDim || darkTheme.primary, lightTheme.primaryFixedDim || lightTheme.primary);
        addColor("on_primary_fixed", darkTheme.onPrimaryFixed || darkTheme.primaryText, lightTheme.onPrimaryFixed || lightTheme.primaryText);
        addColor("on_primary_fixed_variant", darkTheme.onPrimaryFixedVariant || darkTheme.primaryText, lightTheme.onPrimaryFixedVariant || lightTheme.primaryText);
        addColor("secondary_fixed", darkTheme.secondaryFixed || darkTheme.secondary, lightTheme.secondaryFixed || lightTheme.secondary);
        addColor("secondary_fixed_dim", darkTheme.secondaryFixedDim || darkTheme.secondary, lightTheme.secondaryFixedDim || lightTheme.secondary);
        addColor("on_secondary_fixed", darkTheme.onSecondaryFixed || darkTheme.primaryText, lightTheme.onSecondaryFixed || lightTheme.primaryText);
        addColor("on_secondary_fixed_variant", darkTheme.onSecondaryFixedVariant || darkTheme.primaryText, lightTheme.onSecondaryFixedVariant || lightTheme.primaryText);
        addColor("tertiary_fixed", darkTheme.tertiaryFixed || darkTheme.tertiary || darkTheme.secondary, lightTheme.tertiaryFixed || lightTheme.tertiary || lightTheme.secondary);
        addColor("tertiary_fixed_dim", darkTheme.tertiaryFixedDim || darkTheme.tertiary || darkTheme.secondary, lightTheme.tertiaryFixedDim || lightTheme.tertiary || lightTheme.secondary);
        addColor("on_tertiary_fixed", darkTheme.onTertiaryFixed || darkTheme.primaryText, lightTheme.onTertiaryFixed || lightTheme.primaryText);
        addColor("on_tertiary_fixed_variant", darkTheme.onTertiaryFixedVariant || darkTheme.primaryText, lightTheme.onTertiaryFixedVariant || lightTheme.primaryText);

        return colors;
    }

    // A user who picked another gtk-theme keeps it; only the explicit apply claims it.
    function refreshGtkTheme(colorsChanged, claimTheme) {
        const isLight = (typeof SessionData !== "undefined" && SessionData.isLightMode);
        const theme = isLight ? "adw-gtk3" : "adw-gtk3-dark";
        const schema = "org.gnome.desktop.interface";
        const key = "gtk-theme";
        // A light or empty intermediate latches portal-less Chromium to light;
        // HighContrast* latches GTK4 to prefers-contrast until restart.
        const reset = GSettings.setCmd(schema, key, isLight ? "Adwaita" : "adw-gtk3");
        const apply = GSettings.setCmd(schema, key, theme);
        const backup = `${configDir}/gtk-3.0/gtk-theme.dms-backup`;
        const guard = claimTheme ? `case "$cur" in adw-gtk3|adw-gtk3-dark|'') ;; *) [ -e '${backup}' ] || printf '%s\\n' "$cur" > '${backup}' ;; esac; ` : `case "$cur" in adw-gtk3|adw-gtk3-dark) ;; *) exit 0 ;; esac; `;
        const reload = colorsChanged ? `${reset}; ${apply}` : ":";
        const script = `cur=$(${GSettings.getCmd(schema, key)}); ${guard}if [ "$cur" != "${theme}" ]; then ${apply}; else ${reload}; fi`;

        Proc.runCommand("gtkRefresher", ["sh", "-c", script], (output, exitCode) => {
            if (exitCode !== 0) {
                log.warn("Failed to refresh gtk-theme");
            }
        });
    }

    function patchGtk3colors(claimTheme) {
        const isLight = (typeof SessionData !== "undefined" && SessionData.isLightMode);
        Proc.runCommand("gtk3Patcher", ["bash", shellDir + "/scripts/gtk.sh", configDir, "patch", isLight], (output, exitCode) => {
            switch (exitCode) {
            case 0:
                refreshGtkTheme(true, claimTheme);
                break;
            case 3:
                refreshGtkTheme(false, claimTheme);
                break;
            case 2:
                break;
            default:
                log.warn(`Failed to patch GTK3 colors: ${output}`);
            }
        });
    }

    function applyGtkColors() {
        if (!matugenAvailable) {
            if (typeof ToastService !== "undefined") {
                ToastService.showError(I18n.tr("%1 not available or disabled - cannot apply %2 colors", "error toast, %1 is matugen, %2 is GTK or Qt").arg("matugen").arg("GTK"));
            }
            return;
        }

        const isLight = (typeof SessionData !== "undefined" && SessionData.isLightMode) ? "true" : "false";
        Proc.runCommand("gtkApplier", ["bash", shellDir + "/scripts/gtk.sh", configDir, "apply", isLight], (output, exitCode) => {
            if (exitCode === 0) {
                patchGtk3colors(true);
                if (typeof ToastService !== "undefined" && !root.matugenToastSuppressed) {
                    ToastService.showInfo(I18n.tr("GTK colors applied successfully"));
                }
            } else {
                if (typeof ToastService !== "undefined") {
                    ToastService.showError(I18n.tr("Failed to apply %1 colors", "error toast, %1 is GTK or Qt").arg("GTK"));
                }
            }
        });
    }

    function applyQtColors() {
        if (!matugenAvailable) {
            if (typeof ToastService !== "undefined") {
                ToastService.showError(I18n.tr("%1 not available or disabled - cannot apply %2 colors", "error toast, %1 is matugen, %2 is GTK or Qt").arg("matugen").arg("Qt"));
            }
            return;
        }

        const isQtengineActive = SettingsData.qtengineActive;
        let pendingAppliers = isQtengineActive ? 2 : 1;
        let anyApplierSucceeded = false;
        let qtengineFailed = false;

        const finishApplyQtColors = succeeded => {
            anyApplierSucceeded = anyApplierSucceeded || succeeded;
            pendingAppliers -= 1;
            if (pendingAppliers !== 0)
                return;
            if (typeof ToastService === "undefined")
                return;
            if (anyApplierSucceeded && !qtengineFailed) {
                ToastService.showInfo(I18n.tr("Qt colors applied successfully"));
            } else {
                ToastService.showError(I18n.tr("Failed to apply %1 colors").arg("Qt"));
            }
        };

        Proc.runCommand("qtApplier", ["bash", shellDir + "/scripts/qt.sh", configDir], (output, exitCode) => {
            finishApplyQtColors(exitCode === 0);
        });

        if (isQtengineActive) {
            Proc.runCommand("qtengineApplier", [Proc.dmsBin, "matugen", "qtengine", "--config-dir", configDir], (output, exitCode) => {
                qtengineFailed = exitCode !== 0;
                finishApplyQtColors(exitCode === 0);
            });
        }
    }

    function toColor(c) {
        return mainPalette.toColor(c);
    }

    function withAlpha(c, a) {
        return mainPalette.withAlpha(c, a);
    }

    function blendAlpha(c, a) {
        return mainPalette.blendAlpha(c, a);
    }

    function hoverTint(base) {
        return mainPalette.hoverTint(base);
    }

    function _blend(c1, c2, r) {
        return mainPalette._blend(c1, c2, r);
    }

    function blend(c1, c2, r) {
        return mainPalette.blend(c1, c2, r);
    }

    function luminance(c) {
        return mainPalette.luminance(c);
    }

    function isLightColor(c, threshold = 0.5) {
        return mainPalette.isLightColor(c, threshold);
    }

    function getFillMode(modeName) {
        switch (modeName) {
        case "Stretch":
            return Image.Stretch;
        case "Fit":
        case "PreserveAspectFit":
            return Image.PreserveAspectFit;
        case "Fill":
        case "PreserveAspectCrop":
            return Image.PreserveAspectCrop;
        case "Tile":
            return Image.Tile;
        case "TileVertically":
            return Image.TileVertically;
        case "TileHorizontally":
            return Image.TileHorizontally;
        case "Pad":
            return Image.Pad;
        default:
            return Image.PreserveAspectCrop;
        }
    }

    // Returns numeric fillMode value for shader use (matches shader calculateUV logic)
    function getShaderFillMode(modeName) {
        switch (modeName) {
        case "Stretch":
            return 0;
        case "Fit":
        case "PreserveAspectFit":
            return 1;
        case "Fill":
        case "PreserveAspectCrop":
            return 2;
        case "Tile":
            return 3;
        case "TileVertically":
            return 4;
        case "TileHorizontally":
            return 5;
        case "Pad":
            return 6;
        case "Scrolling":
            return 7;
        default:
            return 2;
        }
    }

    function snap(value, dpr) {
        const s = dpr || 1;
        return Math.round(value * s) / s;
    }

    // Qt rounds a centred anchor offset to whole pixels, so a box must share its content's parity
    function snapEven(value, dpr) {
        const s = dpr || 1;
        return 2 * Math.round(value * s / 2) / s;
    }

    function px(value, dpr) {
        const s = dpr || 1;
        return Math.round(value * s) / s;
    }

    // the epsilon keeps a value already on the grid from gaining a pixel through float error
    function pxCeil(value, dpr) {
        const s = dpr || 1;
        return Math.ceil(value * s - 0.001) / s;
    }

    function barWidgetThickness(innerPadding, dpr) {
        return snapEven(Math.max(20, 26 + innerPadding * 0.6), dpr);
    }

    function barThickness(innerPadding, dpr) {
        return snapEven(Math.max(barWidgetThickness(innerPadding, dpr) + innerPadding + 4, barHeight - 4 - (8 - innerPadding)), dpr);
    }

    function hairline(dpr) {
        return 1 / (dpr || 1);
    }

    Process {
        id: systemThemeGenerator
        running: false
        stdout: SplitParser {
            onRead: data => log.info("Theme worker:", data)
        }
        stderr: SplitParser {
            onRead: data => {
                log.warn("Theme worker:", data);
                _recordWorkerStderr(data);
            }
        }

        // FailedToStart only flips running, it never emits exited
        onRunningChanged: {
            if (!running)
                Qt.callLater(root._workerStartFailed);
        }

        onExited: exitCode => {
            workerRunning = false;
            const currentMode = (typeof SessionData !== "undefined" && SessionData.isLightMode) ? "light" : "dark";

            switch (exitCode) {
            case 0:
                log.info("Matugen worker completed successfully");
                dynamicColorsFileView.reload();
                root.matugenCompleted(currentMode, "success");
                break;
            case 2:
                log.debug("Matugen worker completed with code 2 (no changes needed)");
                root.matugenCompleted(currentMode, "no-changes");
                break;
            default:
                _reportWorkerFailure(I18n.tr("Theme worker failed (%1)", "error toast, %1 is a process exit code").arg(exitCode));
                root.matugenCompleted(currentMode, "error");
            }

            const appliedKey = (exitCode === 0 || exitCode === 2) ? _matugenRunKey : "";
            if (CacheData.matugenAppliedKey !== appliedKey)
                CacheData.set("matugenAppliedKey", appliedKey);

            if (!pendingThemeRequest) {
                if (SettingsData.matugenTemplateGtk)
                    patchGtk3colors(false);
                return;
            }

            const req = pendingThemeRequest;
            pendingThemeRequest = null;
            log.info("Processing queued theme request");
            setDesiredTheme(req.kind, req.value, req.isLight, req.iconTheme, req.matugenType, req.stockColors);
        }
    }

    FileView {
        id: customThemeFileView
        blockLoading: false
        watchChanges: currentTheme === "custom"

        function parseAndLoadTheme() {
            try {
                var themeData = JSON.parse(customThemeFileView.text());
                loadCustomTheme(themeData);
            } catch (e) {
                ToastService.showError(I18n.tr("Invalid JSON format: %1", "custom theme file error toast, %1 is the error message").arg(e.message));
            }
        }

        onLoaded: {
            parseAndLoadTheme();
        }

        onFileChanged: {
            customThemeFileView.reload();
        }

        onLoadFailed: function (error) {
            if (typeof ToastService !== "undefined") {
                ToastService.showError(I18n.tr("Failed to read theme file: %1", "error toast, %1 is the error message").arg(error));
            }
        }
    }

    FileView {
        id: dynamicColorsFileView
        path: stateDir + "/dms-colors.json"
        blockLoading: false
        watchChanges: true

        function parseAndLoadColors() {
            try {
                const colorsText = dynamicColorsFileView.text();
                if (!colorsText)
                    return;
                // the watch and the worker exit both reload the same write; don't parse and rebuild the palette twice
                if (colorsText !== root._appliedColorsText) {
                    root.matugenColors = JSON.parse(colorsText);
                    root._appliedColorsText = colorsText;
                }
                if (typeof SettingsData !== "undefined" && SettingsData.matugenSmartMode && currentTheme === dynamic && root.matugenColors && root.matugenColors.mode && typeof SessionData !== "undefined" && !SessionData.isSwitchingMode) {
                    const resolvedLight = root.matugenColors.mode === "light";
                    if (SessionData.isLightMode !== resolvedLight) {
                        SessionData.setLightMode(resolvedLight, true);
                        SettingsData.updateCosmicThemeMode(resolvedLight);
                    }
                }
                if (typeof ToastService !== "undefined") {
                    ToastService.clearWallpaperError();
                }
            } catch (e) {
                log.error("Failed to parse dynamic colors:", e);
                if (typeof ToastService !== "undefined") {
                    ToastService.wallpaperErrorStatus = "error";
                    ToastService.showError(I18n.tr("Dynamic colors parse error: %1", "error toast, %1 is the error message").arg(e.message));
                }
            }
        }

        onLoaded: {
            _colorsRetryCount = 0;
            if (currentTheme === dynamic)
                colorsFileLoadFailed = false;
            parseAndLoadColors();
        }

        onFileChanged: {
            dynamicColorsFileView.reload();
        }

        onLoadFailed: function (error) {
            if (currentTheme !== dynamic)
                return;

            if (workerRunning) {
                colorsReloadRetry.restart();
                return;
            }

            if (_colorsRetryCount < 3) {
                _colorsRetryCount++;
                colorsReloadRetry.restart();
                return;
            }

            colorsFileLoadFailed = true;
            const stale = Date.now() - _lastGenerateMs > 5000;
            if (matugenAvailable && (rawWallpaperPath || materialWallpaperSeed) && stale) {
                log.debug("Dynamic colors unrecoverable, regenerating");
                generateSystemThemesFromCurrentTheme();
            }
        }

        onPathChanged: {
            colorsFileLoadFailed = false;
        }
    }

    Timer {
        id: colorsReloadRetry
        interval: 150
        repeat: false
        onTriggered: dynamicColorsFileView.reload()
    }

    readonly property bool publishTypography: typeof SettingsData !== "undefined" && SettingsData._hasLoaded
    readonly property string typographyJson: JSON.stringify({
        "fontFamily": fontFamily,
        "monoFontFamily": monoFontFamily,
        "displayFontFamily": displayFontFamily,
        "fontWeight": fontWeight,
        "fontScale": fontScale
    }, null, 2)

    onPublishTypographyChanged: typographyPublishDebounce.restart()
    onTypographyJsonChanged: typographyPublishDebounce.restart()

    FileView {
        id: typographyFileView
        path: root.publishTypography ? root.stateDir + "/dms-typography.json" : ""
        blockLoading: false
        printErrors: false
    }

    Timer {
        id: typographyPublishDebounce
        interval: 250
        repeat: false
        onTriggered: {
            if (!root.publishTypography)
                return;
            typographyFileView.setText(root.typographyJson);
        }
    }

    IpcHandler {
        target: "theme"

        function toggle(): string {
            root.toggleLightMode();
            return root.isLightMode ? "dark" : "light";
        }

        function light(): string {
            root.setLightMode(true, true, true);
            return "light";
        }

        function dark(): string {
            root.setLightMode(false, true, true);
            return "dark";
        }

        function getMode(): string {
            return root.isLightMode ? "light" : "dark";
        }
    }

    Timer {
        id: _themeGenerateDebounce
        interval: 100
        repeat: false
        onTriggered: root._executeThemeGeneration()
    }

    // These timers are for screen transitions, since sometimes QML still beats the niri call
    Timer {
        id: themeTransitionTimer
        interval: 50
        repeat: false
        property string themeName: ""
        property bool savePrefs: true
        onTriggered: root.switchTheme(themeName, savePrefs, false)
    }

    Timer {
        id: lightModeTransitionTimer
        interval: 100
        repeat: false
        property bool lightMode: false
        property bool savePrefs: true
        onTriggered: root.setLightMode(lightMode, savePrefs, false)
    }

    Timer {
        id: themeCategoryTransitionTimer
        interval: 50
        repeat: false
        property string category: ""
        property string defaultTheme: ""
        onTriggered: {
            root.currentThemeCategory = category;
            root.switchTheme(defaultTheme, true, false);
        }
    }
}
