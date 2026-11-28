pragma ComponentBehavior: Bound

import QtQuick
import "../DCommon/Common/Surface.js" as Surface
import "../DCommon/Common/Contrast.js" as Contrast
import "../DCommon/Common/Accents.js" as Accents
import "../DCommon/Common/Tonal.js" as Tonal
import "StockThemes.js" as StockThemes

QtObject {
    id: root

    property string screenName: ""
    property var matugenColors: ({})
    property bool isLightMode: false
    property string currentTheme: "purple"
    property var customThemeData: null
    property var customThemeRawData: null
    property bool blurLayersActive: false
    property bool connectedSurfaceBlurEnabled: true
    property real popupTransparency: 1.0
    property real notepadTransparency: 0.92
    property real floatingWindowTransparency: 1.0
    property bool floatingWindowForegroundLayers: true
    property real floatingWindowForegroundTransparency: 1.0
    property bool foregroundLayers: true
    property real foregroundLayerTransparency: 1.0
    property bool notificationForegroundLayers: true
    property real blurLayerOutlineOpacity: 0
    property real stateLayerHover: 0.08
    property real stateLayerFocus: 0.1
    property real stateLayerPressed: 0.1
    property real stateLayerDrag: 0.16
    property var settingsData: null
    property var themeOwner: null

    readonly property string dynamic: "dynamic"
    readonly property string custom: "custom"
    readonly property color contrastDark: "#000000"
    readonly property color contrastLight: "#ffffff"
    readonly property color lockScreenContentColor: "#ffffff"
    readonly property color screenOffColor: "#000000"
    readonly property real tonalTintAlpha: 0.16
    readonly property real layerOutlineOpacity: blurLayerOutlineOpacity
    readonly property int layerOutlineWidth: layerOutlineOpacity > 0 ? 1 : 0
    readonly property real foregroundAlpha: Surface.foregroundAlpha(foregroundLayers || !blurLayersActive, foregroundLayerTransparency)
    readonly property real floatingWindowForegroundAlpha: Surface.foregroundAlpha(floatingWindowForegroundLayers, floatingWindowForegroundTransparency)
    readonly property real floatingWindowFieldAlpha: floatingWindowForegroundAlpha
    readonly property real popupFieldAlpha: foregroundAlpha

    function toColor(c) {
        if (!c)
            return null;
        if (c.r !== undefined)
            return c;
        try {
            return Qt.color(c);
        } catch (e) {
            return null;
        }
    }

    function withAlpha(c, a) {
        const col = toColor(c);
        if (!col)
            return Qt.rgba(0, 0, 0, 0);
        return Qt.rgba(col.r, col.g, col.b, a);
    }

    function blendAlpha(c, a) {
        const col = toColor(c);
        if (!col)
            return Qt.rgba(0, 0, 0, 0);
        return Qt.rgba(col.r, col.g, col.b, col.a * a);
    }

    function _blend(c1, c2, r) {
        return Qt.rgba(c1.r * (1 - r) + c2.r * r, c1.g * (1 - r) + c2.g * r, c1.b * (1 - r) + c2.b * r, c1.a * (1 - r) + c2.a * r);
    }

    function blend(c1, c2, r) {
        return _blend(c1, c2, r);
    }

    function hoverTint(base) {
        const factor = 1.2;
        return isLightMode ? Qt.darker(base, factor) : Qt.lighter(base, factor);
    }

    function luminance(c) {
        if (!c || c.r === undefined)
            return 0;
        return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    }

    function isLightColor(c, threshold = 0.5) {
        return luminance(c) > threshold;
    }

    function safeColor(value, fallback) {
        try {
            if (value === undefined || value === null || value === "")
                return fallback;
            return Qt.color(value);
        } catch (e) {
            return fallback;
        }
    }

    function getMatugenColor(path, fallback) {
        const colorMode = isLightMode ? "light" : "dark";
        return getMatugenColorForMode(colorMode, path, fallback);
    }

    function getMatugenColorForMode(colorMode, path, fallback) {
        let cur = matugenColors && matugenColors.colors && matugenColors.colors[colorMode];
        for (const part of path.split(".")) {
            if (!cur || typeof cur !== "object" || !(part in cur))
                return fallback;
            cur = cur[part];
        }
        return cur || fallback;
    }

    function buildExtractedDynamicMode(colorMode, name) {
        return {
            "name": name,
            "primary": getMatugenColorForMode(colorMode, "primary", "#42a5f5"),
            "inversePrimary": getMatugenColorForMode(colorMode, "inverse_primary", getMatugenColorForMode(colorMode === "light" ? "dark" : "light", "primary", "#6750a4")),
            "primaryText": getMatugenColorForMode(colorMode, "on_primary", "#ffffff"),
            "primaryContainer": getMatugenColorForMode(colorMode, "primary_container", "#1976d2"),
            "onPrimaryContainer": getMatugenColorForMode(colorMode, "on_primary_container"),
            "secondary": getMatugenColorForMode(colorMode, "secondary", "#8ab4f8"),
            "secondaryContainer": getMatugenColorForMode(colorMode, "secondary_container"),
            "onSecondaryContainer": getMatugenColorForMode(colorMode, "on_secondary_container"),
            "tertiary": getMatugenColorForMode(colorMode, "tertiary", "#efb8c8"),
            "tertiaryContainer": getMatugenColorForMode(colorMode, "tertiary_container", getMatugenColorForMode(colorMode, "surface_container_high", "#292b2f")),
            "onTertiaryContainer": getMatugenColorForMode(colorMode, "on_tertiary_container"),
            "surface": getMatugenColorForMode(colorMode, "surface", "#1a1c1e"),
            "surfaceText": getMatugenColorForMode(colorMode, "on_background", "#e3e8ef"),
            "surfaceVariant": getMatugenColorForMode(colorMode, "surface_variant", "#44464f"),
            "surfaceVariantText": getMatugenColorForMode(colorMode, "on_surface_variant", "#c4c7c5"),
            "surfaceTint": getMatugenColorForMode(colorMode, "surface_tint", "#8ab4f8"),
            "background": getMatugenColorForMode(colorMode, "background", "#1a1c1e"),
            "backgroundText": getMatugenColorForMode(colorMode, "on_background", "#e3e8ef"),
            "outline": getMatugenColorForMode(colorMode, "outline", "#8e918f"),
            "surfaceContainerLowest": getMatugenColorForMode(colorMode, "surface_container_lowest", "#0e1013"),
            "surfaceContainerLow": getMatugenColorForMode(colorMode, "surface_container_low", "#181a1d"),
            "surfaceContainer": getMatugenColorForMode(colorMode, "surface_container", "#1e2023"),
            "surfaceContainerHigh": getMatugenColorForMode(colorMode, "surface_container_high", "#292b2f"),
            "surfaceContainerHighest": getMatugenColorForMode(colorMode, "surface_container_highest", "#343740"),
            "inverseSurface": getMatugenColorForMode(colorMode, "inverse_surface", getMatugenColorForMode(colorMode === "light" ? "dark" : "light", "surface", "#fdf7fe")),
            "inverseOnSurface": getMatugenColorForMode(colorMode, "inverse_on_surface", getMatugenColorForMode(colorMode === "light" ? "dark" : "light", "on_surface", "#302e33")),
            "error": getMatugenColorForMode(colorMode, "error", "#F2B8B5"),
            "errorText": getMatugenColorForMode(colorMode, "on_error"),
            "errorContainer": getMatugenColorForMode(colorMode, "error_container"),
            "errorContainerText": getMatugenColorForMode(colorMode, "on_error_container"),
            "warning": "#FF9800",
            "info": "#2196F3",
            "success": "#4CAF50"
        };
    }

    function wallpaperThemeData(light) {
        switch (currentTheme) {
        case dynamic:
            return buildExtractedDynamicMode(light ? "light" : "dark", "Dynamic");
        case custom:
            if (themeOwner && typeof themeOwner.resolveCustomTheme === "function")
                return themeOwner.resolveCustomTheme(customThemeRawData, light ? "light" : "dark");
            return customThemeData || StockThemes.getThemeByName("purple", light);
        default:
            return StockThemes.getThemeByName(currentTheme, light);
        }
    }

    readonly property var currentThemeData: {
        if (currentTheme === custom)
            return customThemeData || StockThemes.getThemeByName("purple", isLightMode);
        if (currentTheme === dynamic)
            return buildExtractedDynamicMode(isLightMode ? "light" : "dark", "Dynamic");
        return StockThemes.getThemeByName(currentTheme, isLightMode);
    }

    readonly property var dank16: {
        const raw = matugenColors?.dank16;
        if (!raw)
            return null;

        const dark = {};
        const light = {};
        const def = {};

        for (let i = 0; i < 16; i++) {
            const key = "color" + i;
            const c = raw[key];
            if (!c)
                continue;
            dark[key] = c.dark;
            light[key] = c.light;
            def[key] = c.default;
        }

        return {
            dark,
            light,
            "default": def
        };
    }

    property color primary: currentThemeData.primary
    property color primaryText: currentThemeData.primaryText
    property color secondary: currentThemeData.secondary
    property color tertiary: currentThemeData.tertiary || currentThemeData.secondary
    property color surface: currentThemeData.surface
    property color surfaceText: currentThemeData.surfaceText
    property color surfaceVariant: currentThemeData.surfaceVariant
    property color surfaceVariantText: currentThemeData.surfaceVariantText
    property color surfaceTint: currentThemeData.surfaceTint
    property color background: currentThemeData.background
    property color backgroundText: currentThemeData.backgroundText
    property color outline: currentThemeData.outline
    property color outlineVariant: currentThemeData.outlineVariant || withAlpha(outline, 0.6)
    property color surfaceContainerLowest: currentThemeData.surfaceContainerLowest || blend(surfaceContainer, surface, 1.2)
    property color surfaceContainerLow: currentThemeData.surfaceContainerLow || blend(surface, surfaceContainer, 0.667)
    property color surfaceContainer: currentThemeData.surfaceContainer
    property color surfaceContainerHigh: currentThemeData.surfaceContainerHigh
    property color surfaceContainerHighest: currentThemeData.surfaceContainerHighest || surfaceContainerHigh
    property color surfaceBright: currentThemeData.surfaceBright || (isLightMode ? surface : surfaceContainerHighest)
    property color surfaceDim: currentThemeData.surfaceDim || (isLightMode ? surfaceContainer : background)
    readonly property color hostSurface: settingsData === null ? surface : surfaceRoleColor(settingsData.hostSurfaceColor, settingsData.hostSurfaceCustomColor, surface)
    readonly property color cardSurface: settingsData === null ? surfaceContainer : surfaceRoleColor(settingsData.cardSurfaceColor, settingsData.cardSurfaceCustomColor, surfaceContainer)
    readonly property color chipSurface: settingsData === null ? surfaceContainerHigh : surfaceRoleColor(settingsData.chipSurfaceColor, settingsData.chipSurfaceCustomColor, surfaceContainerHigh)
    readonly property color chipSurfaceNested: settingsData === null ? surfaceContainerHighest : surfaceRoleColor(settingsData.chipSurfaceNestedColor, settingsData.chipSurfaceNestedCustomColor, surfaceContainerHighest)
    readonly property color tooltipSurface: settingsData === null ? inverseSurface : surfaceRoleColor(settingsData.tooltipSurfaceColor, settingsData.tooltipSurfaceCustomColor, inverseSurface)
    readonly property color tooltipText: Contrast.readableOn(tooltipSurface, [inverseOnSurface, surfaceText, (isLightColor(tooltipSurface) ? contrastDark : contrastLight)])
    readonly property real containerSaturation: settingsData === null ? 1 : settingsData.containerSaturation / 100
    readonly property real containerTint: (currentThemeData.containerTint ?? Tonal.defaultTint(surfaceContainer)) * containerSaturation
    property color primaryContainer: currentThemeData.softPrimaryContainer || Tonal.softContainer(primary, surfaceContainer, containerTint)
    property color secondaryContainer: currentThemeData.secondaryContainer || blend(surfaceContainerHigh, secondary, 0.35)
    property color tertiaryContainer: currentThemeData.tertiaryContainer || blend(surfaceContainerHigh, tertiary, 0.35)
    readonly property real selectedContainerTint: currentThemeData.selectedContainerTint ?? 0.2
    readonly property bool themedSelectedContainer: !!currentThemeData.secondaryContainer && Contrast.isTonal(secondaryContainer, onSecondaryContainer) && Contrast.isTonal(secondaryContainer, surfaceText)
    readonly property color selectedContainer: currentThemeData.selectedContainer || (themedSelectedContainer ? secondaryContainer : Contrast.subtleTint(surfaceContainerHigh, primary, surfaceText, selectedContainerTint))
    readonly property color accentOnSelectedContainer: currentThemeData.accentOnSelectedContainer || (Contrast.ratio(primary, selectedContainer) >= 3 ? primary : onSelectedContainer)
    readonly property color accentOnPrimaryContainer: currentThemeData.accentOnPrimaryContainer || (Contrast.ratio(primary, primaryContainer) >= 3 ? primary : onPrimaryContainer)
    readonly property var accents: Accents.derive(primary, isLightMode, currentThemeData.accents ?? null)
    property color inversePrimary: currentThemeData.inversePrimary || wallpaperThemeData(!isLightMode).primary
    property color inverseSurface: currentThemeData.inverseSurface || surfaceText
    property color inverseOnSurface: currentThemeData.inverseOnSurface || surface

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
    property color onSurface_10: withAlpha(onSurface, 0.1)
    property color onSurface_12: withAlpha(onSurface, 0.12)
    property color onSurface_38: withAlpha(onSurface, 0.38)
    property color onSurfaceVariant_30: withAlpha(onSurfaceVariant, 0.30)
    property color onSurfaceVariant_40
    readonly property list<QtObject> roleBindings: [
        Binding {
            target: root
            property: "onSurfaceVariant_40"
            value: root.withAlpha(root.onSurfaceVariant, 0.4)
        },
        Binding {
            target: root
            property: "onError"
            value: root.currentThemeData.errorText || root.getMatugenColor("on_error", root.surface)
        },
        Binding {
            target: root
            property: "onErrorContainer"
            value: root.currentThemeData.errorContainerText || root.getMatugenColor("on_error_container", root.blend(root.surfaceText, root.error, 0.5))
        },
        Binding {
            target: root
            property: "onSurface"
            value: root.surfaceText
        },
        Binding {
            target: root
            property: "onSurfaceVariant"
            value: root.surfaceVariantText
        },
        Binding {
            target: root
            property: "onPrimary"
            value: root.primaryText
        },
        Binding {
            target: root
            property: "onPrimaryContainer"
            value: {
                const explicit = root.currentThemeData.onPrimaryContainer || root.currentThemeData.primaryContainerText;
                if (!explicit)
                    return Contrast.readableOn(root.primaryContainer, root.onContainerCandidates);
                if (root.currentThemeData.softPrimaryContainer)
                    return explicit;
                return Contrast.readableOn(root.primaryContainer, [Qt.color(explicit)].concat(root.onContainerCandidates));
            }
        },
        Binding {
            target: root
            property: "onSecondaryContainer"
            value: root.currentThemeData.onSecondaryContainer || Contrast.readableOn(root.secondaryContainer, root.onContainerCandidates)
        },
        Binding {
            target: root
            property: "onTertiaryContainer"
            value: root.currentThemeData.onTertiaryContainer || Contrast.readableOn(root.tertiaryContainer, root.onContainerCandidates)
        },
        Binding {
            target: root
            property: "onSelectedContainer"
            value: root.currentThemeData.onSelectedContainer || (root.currentThemeData.selectedContainer ? Contrast.readableOn(root.selectedContainer, root.onContainerCandidates) : root.themedSelectedContainer ? root.onSecondaryContainer : root.surfaceText)
        }
    ]
    readonly property var onContainerCandidates: [surfaceText, surface, contrastLight, contrastDark]

    property color error: currentThemeData.error || "#F2B8B5"
    property color errorContainer: currentThemeData.errorContainer || getMatugenColor("error_container", blend(surfaceContainerHigh, error, 0.35))
    property color warning: currentThemeData.warning || "#FF9800"
    property color info: currentThemeData.info || "#2196F3"
    property color tempWarning: "#ff9933"
    property color tempDanger: "#ff5555"
    property color success: currentThemeData.success || "#4CAF50"

    property color primaryHover: withAlpha(primary, 0.12)
    property color primaryHoverLight: withAlpha(primary, (!foregroundLayers && blurLayersActive) ? 0.12 : 0.08)
    property color primaryPressed: withAlpha(primary, (!foregroundLayers && blurLayersActive) ? 0.24 : 0.16)
    property color primarySelected: withAlpha(primary, 0.3)
    property color primaryBackground: withAlpha(primary, 0.04)

    property color secondaryHover: withAlpha(secondary, 0.08)

    property color surfaceHover: withAlpha(surfaceVariant, 0.08)
    property color surfacePressed: withAlpha(surfaceVariant, 0.12)
    property color surfaceSelected: withAlpha(surfaceVariant, 0.15)
    property color surfaceLight: withAlpha(surfaceVariant, (!foregroundLayers && blurLayersActive) ? 0.3 : 0.1)
    property color surfaceVariantAlpha: withAlpha(surfaceVariant, 0.2)

    readonly property color readableSurface: withAlpha(hostSurface, popupTransparency)
    readonly property color readableSurfaceHigh: withAlpha(cardSurface, popupTransparency)
    readonly property color floatingSurface: readableSurface
    readonly property color floatingSurfaceHigh: foregroundColor(cardSurface)
    readonly property color floatingWindowSurface: withAlpha(hostSurface, floatingWindowTransparency)
    readonly property color floatingWindowSurfaceHigh: foregroundColor(cardSurface, true)
    readonly property color floatingWindowNestedSurface: floatingWindowSurfaceHigh
    readonly property color notepadWindowSurface: withAlpha(hostSurface, notepadTransparency)
    readonly property color nestedSurface: floatingSurfaceHigh
    readonly property color notificationFloatingSurface: notificationForegroundLayers ? readableSurface : withAlpha(readableSurface, 0)
    readonly property color notificationFloatingSurfaceHigh: notificationForegroundLayers ? readableSurfaceHigh : withAlpha(readableSurfaceHigh, 0)
    readonly property color notificationNestedSurface: notificationFloatingSurfaceHigh
    readonly property color notificationChipSurface: notificationForegroundLayers ? chipSurface : withAlpha(onSurface, stateLayerFocus)
    readonly property color floatingWindowFieldColor: withAlpha(chipSurface, floatingWindowFieldAlpha)
    readonly property color popupFieldColor: withAlpha(chipSurface, popupFieldAlpha)
    readonly property color popupFieldBorderColor: withAlpha(outline, blurLayersActive ? 0.16 : layerOutlineOpacity)
    readonly property color popupFieldFocusedBorderColor: withAlpha(primary, blurLayersActive ? 0.72 : 1.0)
    readonly property color floatingWindowFieldBorderColor: popupFieldBorderColor
    readonly property color floatingWindowFieldFocusedBorderColor: popupFieldFocusedBorderColor
    property color surfaceTextHover: withAlpha(surfaceText, 0.08)
    property color surfaceTextAlpha: withAlpha(surfaceText, 0.3)
    property color surfaceTextLight: withAlpha(surfaceText, 0.06)
    property color surfaceTextSecondary: withAlpha(surfaceText, 0.6)
    property color surfaceTextMedium: withAlpha(surfaceText, 0.7)

    property color outlineButton: withAlpha(outline, 0.5)
    property color outlineLight: withAlpha(outline, Math.min(1, layerOutlineOpacity * 0.625))
    property color outlineMedium: withAlpha(outline, layerOutlineOpacity)
    property color outlineStrong: withAlpha(outline, Math.min(1, layerOutlineOpacity * 1.5))
    property color outlineHeavy: withAlpha(outline, 0.2)

    property color errorHover: withAlpha(error, 0.12)
    property color errorPressed: withAlpha(error, 0.16)
    property color errorSelected: withAlpha(error, 0.3)
    property color warningHover: withAlpha(warning, 0.12)

    readonly property color focusRingColor: {
        if (!settingsData)
            return primary;
        switch (settingsData.focusRingColor) {
        case "secondary":
            return secondary;
        case "outline":
            return outline;
        case "surfaceText":
            return surfaceText;
        default:
            return primary;
        }
    }
    readonly property color scrimColor: currentThemeData.scrim || "#000000"
    readonly property color backdropColor: surface.hslLightness >= 0.5 ? surfaceDim : scrimColor
    readonly property color avatarRingColor: !settingsData ? surfaceVariant : (settingsData.avatarRing === "outline" ? surfaceVariant : roleColor(settingsData.avatarRing))

    readonly property color ccTileActiveBg: {
        if (!settingsData)
            return primary;
        switch (settingsData.controlCenterTileColorMode) {
        case "primaryContainer":
            return primaryContainer;
        case "secondary":
            return secondary;
        case "surfaceVariant":
            return surfaceVariant;
        default:
            return primary;
        }
    }
    readonly property color ccPillInactiveBg: (!foregroundLayers && blurLayersActive) ? withAlpha(cardSurface, 0.08) : nestedSurface
    readonly property color ccIconBoxInactiveBg: (!foregroundLayers && blurLayersActive) ? withAlpha(chipSurfaceNested, 0.16) : foregroundColor(chipSurfaceNested)
    readonly property color ccTileActiveText: {
        if (!settingsData)
            return primaryText;
        switch (settingsData.controlCenterTileColorMode) {
        case "primaryContainer":
            return onPrimaryContainer;
        case "secondary":
            return surfaceText;
        case "surfaceVariant":
            return surfaceText;
        default:
            return primaryText;
        }
    }

    readonly property color buttonBg: {
        if (!settingsData)
            return primary;
        switch (settingsData.buttonColorMode) {
        case "primaryContainer":
            return primaryContainer;
        case "secondary":
            return secondary;
        case "surfaceVariant":
            return surfaceVariant;
        default:
            return primary;
        }
    }
    readonly property color buttonText: {
        if (!settingsData)
            return primaryText;
        switch (settingsData.buttonColorMode) {
        case "primaryContainer":
            return onPrimaryContainer;
        case "secondary":
            return surfaceText;
        case "surfaceVariant":
            return surfaceText;
        default:
            return primaryText;
        }
    }
    readonly property color buttonHover: {
        if (!settingsData)
            return primaryHover;
        switch (settingsData.buttonColorMode) {
        case "primaryContainer":
            return withAlpha(primary, 0.12);
        case "secondary":
            return withAlpha(surfaceText, 0.12);
        case "surfaceVariant":
            return withAlpha(surfaceText, 0.12);
        default:
            return primaryHover;
        }
    }
    readonly property color buttonPressed: {
        if (!settingsData)
            return primaryPressed;
        switch (settingsData.buttonColorMode) {
        case "primaryContainer":
            return withAlpha(primary, 0.16);
        case "secondary":
            return withAlpha(surfaceText, 0.16);
        case "surfaceVariant":
            return withAlpha(surfaceText, 0.16);
        default:
            return primaryPressed;
        }
    }

    property color shadowMedium: Qt.rgba(0, 0, 0, 0.08)
    property color shadowStrong: Qt.rgba(0, 0, 0, 0.3)

    readonly property color widgetBackgroundCustomBaseColor: safeColor(settingsData ? settingsData.widgetBackgroundCustomColor : "#6750A4", primaryContainer)
    readonly property real widgetBackgroundCustomStrength: Math.max(0, Math.min(1, settingsData ? (settingsData.widgetBackgroundCustomStrength ?? 0.4) : 0.4))

    property var widgetBaseBackgroundColor: {
        const colorMode = settingsData ? settingsData.widgetBackgroundColor : "default";
        switch (colorMode) {
        case "default":
            return cardSurface;
        case "s":
            return surface;
        case "sc":
            return surfaceContainer;
        case "sch":
            return surfaceContainerHigh;
        case "primaryContainer":
            return primaryContainer;
        case "secondaryContainer":
            return secondaryContainer;
        case "tertiaryContainer":
            return tertiaryContainer;
        case "custom":
            return blend(surfaceContainerHigh, widgetBackgroundCustomBaseColor, widgetBackgroundCustomStrength);
        case "sth":
        default:
            return surfaceTextHover;
        }
    }

    property color widgetBaseHoverColor: {
        const blended = blend(widgetBaseBackgroundColor, primary, 0.1);
        return withAlpha(blended, Math.max(0.3, blended.a));
    }

    property color widgetIconColor: surfaceText
    property color widgetInactiveIconColor: withAlpha(widgetIconColor, 0.6)
    property color widgetTextColor: {
        if (!settingsData)
            return surfaceText;
        return settingsData.widgetColorMode === "colorful" ? primary : surfaceText;
    }

    readonly property color circularWavyProgressColor: primary
    readonly property color circularWavyProgressTrackColor: secondaryContainer
    readonly property color blurBorderColor: {
        if (!(settingsData?.blurBorderEnabled ?? false))
            return "transparent";
        const opacity = settingsData?.blurBorderOpacity ?? 0.35;
        switch (settingsData?.blurBorderColor ?? "outline") {
        case "primary":
            return withAlpha(primary, opacity);
        case "secondary":
            return withAlpha(secondary, opacity);
        case "surfaceText":
            return withAlpha(surfaceText, opacity);
        case "custom":
            return withAlpha(Qt.color(settingsData?.blurBorderCustomColor ?? "#ffffff"), opacity);
        default:
            return withAlpha(outline, opacity);
        }
    }

    function accent(name) {
        return accents[name] ?? null;
    }

    function foregroundColor(baseColor, floatingWindow = false) {
        return blendAlpha(baseColor, floatingWindow ? floatingWindowForegroundAlpha : foregroundAlpha);
    }

    function surfaceRoleColor(mode, customColor, fallback) {
        switch (mode ?? "default") {
        case "default":
            return fallback;
        case "custom":
            return Qt.color(customColor);
        default:
            return roleColor(mode);
        }
    }

    function roleColor(mode) {
        switch (mode) {
        case "primary":
        case "pri":
            return primary;
        case "primaryContainer":
            return primaryContainer;
        case "secondary":
        case "sec":
            return secondary;
        case "secondaryContainer":
            return secondaryContainer;
        case "tertiary":
        case "ter":
            return tertiary;
        case "tertiaryContainer":
            return tertiaryContainer;
        case "surfaceText":
            return surfaceText;
        case "surfaceVariant":
            return surfaceVariant;
        case "s":
            return surface;
        case "scll":
            return surfaceContainerLowest;
        case "scl":
            return surfaceContainerLow;
        case "sc":
            return surfaceContainer;
        case "sch":
            return surfaceContainerHigh;
        case "schh":
            return surfaceContainerHighest;
        case "inverseSurface":
            return inverseSurface;
        case "sth":
            return surfaceTextHover;
        case "error":
        case "err":
            return error;
        default:
            return withAlpha(surface, 0);
        }
    }

    function wallpaperPalette(light = isLightMode) {
        if (light === isLightMode)
            return {
                primary,
                secondary,
                tertiary,
                primaryContainer,
                secondaryContainer,
                tertiaryContainer,
                inversePrimary,
                contrastDark,
                surface
            };
        const data = wallpaperThemeData(light);
        const container = Qt.color(data.surfaceContainer);
        const high = Qt.color(data.surfaceContainerHigh);
        const primaryColor = Qt.color(data.primary);
        const secondaryColor = Qt.color(data.secondary);
        const tertiaryColor = Qt.color(data.tertiary || data.secondary);
        const tint = (data.containerTint ?? Tonal.defaultTint(container)) * containerSaturation;
        return {
            primary: primaryColor,
            secondary: secondaryColor,
            tertiary: tertiaryColor,
            primaryContainer: data.softPrimaryContainer || Tonal.softContainer(primaryColor, container, tint),
            secondaryContainer: data.secondaryContainer || blend(high, secondaryColor, 0.35),
            tertiaryContainer: data.tertiaryContainer || blend(high, tertiaryColor, 0.35),
            inversePrimary: data.inversePrimary || wallpaperThemeData(!light).primary,
            contrastDark,
            surface: data.surface
        };
    }

    function elevationShadowColor(level) {
        const alpha = (level && level.alpha !== undefined) ? level.alpha : 0.3;
        let r = 0, g = 0, b = 0;
        if (settingsData && settingsData.m3ElevationColorMode) {
            const mode = settingsData.m3ElevationColorMode;
            if (mode === "black") {
                r = 0;
                g = 0;
                b = 0;
            } else if (mode === "text") {
                r = surfaceText.r;
                g = surfaceText.g;
                b = surfaceText.b;
            } else if (mode === "primary") {
                r = primary.r;
                g = primary.g;
                b = primary.b;
            } else if (mode === "surfaceVariant") {
                r = surfaceVariant.r;
                g = surfaceVariant.g;
                b = surfaceVariant.b;
            } else if (mode === "custom" && settingsData.m3ElevationCustomColor) {
                const c = Qt.color(settingsData.m3ElevationCustomColor);
                r = c.r;
                g = c.g;
                b = c.b;
            }
        }
        return Qt.rgba(r, g, b, alpha);
    }

    function elevationAmbient(level) {
        const blur = (level && level.blurPx !== undefined) ? Math.max(0, level.blurPx) : 0;
        const alpha = ((level && level.alpha !== undefined) ? level.alpha : 0.3) * 0.5;
        return {
            blurPx: blur * 1.75,
            spreadPx: 1,
            alpha: alpha
        };
    }

    function elevationOffsetXFor(level, direction, fallback) {
        if (themeOwner && typeof themeOwner.elevationOffsetXFor === "function")
            return themeOwner.elevationOffsetXFor(level, direction, fallback);
        return level?.offsetX ?? 0;
    }

    function elevationOffsetYFor(level, direction, fallback) {
        if (themeOwner && typeof themeOwner.elevationOffsetYFor === "function")
            return themeOwner.elevationOffsetYFor(level, direction, fallback);
        return level?.offsetY ?? (fallback ?? 0);
    }
}
