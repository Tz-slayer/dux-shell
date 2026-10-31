import QtQuick
import Quickshell
import Quickshell.Io
import qs.Common
import qs.Modals.Common
import qs.Modals.FileBrowser
import qs.Services
import qs.DCommon.Widgets
import qs.Modules.Settings.Widgets
import "../../DCommon/Common/MaterialWallpaper.js" as Art

Item {
    id: root

    property var parentModal: null

    readonly property bool perMonitor: SessionData.perMonitorWallpaper
    readonly property bool perMode: SessionData.perModeWallpaper
    readonly property string selectedScreen: SettingsUiState.selectedWallpaperScreen || firstScreenName()
    readonly property string currentWallpaper: {
        SessionData.monitorWallpapers;
        return perMonitor ? SessionData.getMonitorWallpaper(selectedScreen) : SessionData.wallpaperPath;
    }
    readonly property var materialTarget: SessionData.materialWallpaperTarget(selectedScreen)
    readonly property var materialEntry: SessionData.materialWallpaperEntry(materialTarget)
    readonly property string materialPreset: Art.resolvePreset(materialEntry.preset, SessionData.materialWallpaperProfiles)
    readonly property bool materialWallpaper: currentWallpaper === ""
    readonly property var selectedDisplay: Quickshell.screens.find(screen => screen.name === selectedScreen) ?? Quickshell.screens[0]
    readonly property real displayAspectRatio: selectedDisplay ? selectedDisplay.width / selectedDisplay.height : Art.designWidth / Art.designHeight
    readonly property bool hasWallpaper: currentWallpaper !== ""
    readonly property bool wallpaperIsImage: hasWallpaper && !currentWallpaper.startsWith("#")
    readonly property bool cyclingEnabled: {
        SessionData.monitorCyclingSettings;
        return perMonitor ? SessionData.getMonitorCyclingSettings(selectedScreen).enabled : SessionData.wallpaperCyclingEnabled;
    }
    readonly property string pendingWallpaperInstall: PopoutService.pendingWallpaperInstall

    function firstScreenName() {
        const screens = Quickshell.screens;
        return screens.length > 0 ? screens[0].name : "";
    }

    function screenNames() {
        const names = [];
        const screens = Quickshell.screens;
        for (let i = 0; i < screens.length; i++)
            names.push(SettingsData.getScreenDisplayName(screens[i]));
        return names;
    }

    function screenForDisplayName(value) {
        const screens = Quickshell.screens;
        for (let i = 0; i < screens.length; i++) {
            if (SettingsData.getScreenDisplayName(screens[i]) === value)
                return screens[i].name;
        }
        return "";
    }

    function displayNameForScreen(name) {
        const screens = Quickshell.screens;
        for (let i = 0; i < screens.length; i++) {
            if (screens[i].name === name)
                return SettingsData.getScreenDisplayName(screens[i]);
        }
        return I18n.tr("No displays");
    }

    onPendingWallpaperInstallChanged: Qt.callLater(offerPendingInstall)

    function offerPendingInstall() {
        const payload = PopoutService.pendingWallpaperInstall;
        if (!payload)
            return;
        PopoutService.pendingWallpaperInstall = "";
        const layout = Art.parseInstallPayload(payload);
        if (!layout) {
            ToastService.showError(I18n.tr("Invalid wallpaper layout", "material wallpaper import error"));
            return;
        }
        const name = layout.name || Art.profileId("", SessionData.materialWallpaperProfiles);
        profileConfirm.showWithOptions({
            "title": I18n.tr("Install wallpaper", "material wallpaper install dialog title"),
            "message": I18n.tr("Install wallpaper '%1'?", "material wallpaper install confirmation").arg(name),
            "confirmText": I18n.tr("Install", "install action button"),
            "cancelText": I18n.tr("Cancel"),
            "onConfirm": () => root.installLayout(layout, "")
        });
    }

    function installLayout(layout, fallbackName) {
        const id = SessionData.addMaterialWallpaperProfile(layout, fallbackName);
        if (!id) {
            ToastService.showError(I18n.tr("Invalid wallpaper layout", "material wallpaper import error"));
            return;
        }
        SessionData.setMaterialWallpaperPreset(materialTarget, id);
    }

    function importLayoutFile(path) {
        layoutFile.path = "";
        layoutFile.path = path;
    }

    function openLayoutBrowser() {
        layoutBrowserLoader.active = true;
        if (layoutBrowserLoader.item)
            layoutBrowserLoader.item.open();
    }

    function confirmRemoveProfile(id, label) {
        profileConfirm.showWithOptions({
            "title": I18n.tr("Delete"),
            "message": I18n.tr("Delete wallpaper '%1'?", "material wallpaper delete confirmation").arg(label),
            "confirmText": I18n.tr("Delete"),
            "cancelText": I18n.tr("Cancel"),
            "confirmColor": Theme.error,
            "onConfirm": () => SessionData.removeMaterialWallpaperProfile(id)
        });
    }

    SettingsPage {
        SettingsCard {
            tab: "wallpaper"
            tags: ["background", "image", "picture", "fill", "cycling", "transition", "monitor", "display"]
            title: I18n.tr("Wallpaper")
            settingKey: "wallpaperOptions"

            SettingsRow {
                tab: "wallpaper"
                settingKey: "materialPresets"
                tags: ["material", "shape", "preset", "dank", "bloom", "orbit", "garden", "petal", "dune"]
                visible: root.materialWallpaper
                title: I18n.tr("Material", "wallpaper type")
                subtitle: I18n.tr("Shown while no image or color is set", "Material wallpaper presets description")
                modified: root.materialPreset !== Art.defaultPreset
                onResetRequested: SessionData.setMaterialWallpaperPreset(root.materialTarget, Art.defaultPreset)
                body: MaterialWallpaperPresets {
                    preset: root.materialPreset
                    seed: root.materialEntry.seed
                    aspectRatio: root.displayAspectRatio
                    onSelected: preset => SessionData.setMaterialWallpaperPreset(root.materialTarget, preset)
                    onRemoveRequested: (preset, label) => root.confirmRemoveProfile(preset, label)
                    onImportRequested: root.openLayoutBrowser()
                }

                DButton {
                    visible: Art.hiddenBuiltins(SessionData.materialWallpaperProfiles).length > 0
                    text: I18n.tr("Restore")
                    iconName: "restore"
                    onClicked: SessionData.restoreMaterialWallpaperProfiles()
                }

                DButton {
                    text: I18n.tr("Create")
                    iconName: "open_in_new"
                    tooltipText: Site.wallpaperCreator
                    onClicked: Qt.openUrlExternally(Site.wallpaperCreator)
                }
            }

            SettingsDropdownRow {
                id: fillModeRow

                readonly property var fillModes: ["Stretch", "Fit", "Fill", "Scrolling", "Tile", "TileVertically", "TileHorizontally", "Pad"]
                readonly property var fillModeLabels: [I18n.tr("Stretch", "wallpaper fill mode"), I18n.tr("Fit", "wallpaper fill mode"), I18n.tr("Fill", "wallpaper fill mode"), I18n.tr("Scroll", "wallpaper fill mode"), I18n.tr("Tile", "wallpaper fill mode"), I18n.tr("Tile Vertically", "wallpaper fill mode"), I18n.tr("Tile Horizontally", "wallpaper fill mode"), I18n.tr("Pad", "wallpaper fill mode")]
                // dms picks the animation driver at launch from this setting
                readonly property bool simpleAnimationDriver: Quickshell.env("QSG_USE_SIMPLE_ANIMATION_DRIVER") === "1"
                readonly property bool driverMismatch: (SettingsData.wallpaperFillMode === "Scrolling") !== simpleAnimationDriver

                tab: "wallpaper"
                tags: ["background", "fill", "fit", "stretch", "tile", "scale"]
                settingKey: "wallpaperFillMode"
                resetKeys: root.perMonitor ? [] : ["wallpaperFillMode"]
                text: I18n.tr("Fill mode")
                description: driverMismatch ? I18n.tr("Requires restart") : ""
                visible: root.wallpaperIsImage
                dropdownWidth: 190
                options: fillModeLabels
                optionIcons: ["aspect_ratio", "fit_screen", "zoom_out_map", "swipe", "grid_view", "view_agenda", "view_column", "padding"]
                currentValue: {
                    SessionData.monitorWallpaperFillModes;
                    const mode = root.perMonitor ? SessionData.getMonitorWallpaperFillMode(root.selectedScreen) : SettingsData.wallpaperFillMode;
                    const idx = fillModes.indexOf(mode);
                    return idx >= 0 ? fillModeLabels[idx] : "";
                }
                onValueChanged: value => {
                    const idx = fillModeLabels.indexOf(value);
                    if (idx < 0)
                        return;
                    if (root.perMonitor) {
                        SessionData.setMonitorWallpaperFillMode(root.selectedScreen, fillModes[idx]);
                        return;
                    }
                    SettingsData.set("wallpaperFillMode", fillModes[idx]);
                }
            }

            ColorDropdownRow {
                tab: "wallpaper"
                tags: ["background", "color", "fill", "fit", "custom"]
                settingKey: "wallpaperBackgroundColorMode"
                resetKeys: ["wallpaperBackgroundColorMode", "wallpaperBackgroundCustomColor"]
                text: I18n.tr("Background color")
                visible: root.wallpaperIsImage
                dropdownWidth: 220
                options: [
                    {
                        "value": "black",
                        "previewColor": SettingsData.wallpaperBackgroundColorFor("black"),
                        "label": I18n.tr("Black", "wallpaper background color option")
                    },
                    {
                        "value": "white",
                        "previewColor": SettingsData.wallpaperBackgroundColorFor("white"),
                        "label": I18n.tr("White", "wallpaper background color option")
                    },
                    {
                        "value": "primary",
                        "previewColor": SettingsData.wallpaperBackgroundColorFor("primary"),
                        "label": I18n.tr("Primary")
                    },
                    {
                        "value": "surface",
                        "previewColor": SettingsData.wallpaperBackgroundColorFor("surface"),
                        "label": I18n.tr("Surface Container")
                    },
                    {
                        "value": "custom",
                        "label": I18n.tr("Custom")
                    }
                ]
                currentMode: SettingsData.wallpaperBackgroundColorMode
                customColor: SettingsData.wallpaperBackgroundCustomColor || "#000000"
                pickerTitle: I18n.tr("Background color")
                onModeSelected: mode => SettingsData.set("wallpaperBackgroundColorMode", mode)
                onCustomColorSelected: selectedColor => SettingsData.set("wallpaperBackgroundCustomColor", selectedColor.toString())
            }

            SettingsToggleRow {
                tab: "wallpaper"
                tags: ["per-mode", "light", "dark", "theme"]
                settingKey: "perModeWallpaper"
                text: I18n.tr("Separate light and dark")
                checked: SessionData.perModeWallpaper
                onToggled: toggled => SessionData.setPerModeWallpaper(toggled)
            }

            SettingsToggleRow {
                tab: "wallpaper"
                tags: ["per-monitor", "multi-monitor", "display", "monitor"]
                settingKey: "perMonitorWallpaper"
                text: I18n.tr("Separate per display")
                checked: SessionData.perMonitorWallpaper
                onToggled: toggled => SessionData.setPerMonitorWallpaper(toggled)
            }

            SettingsRow {
                visible: root.perMonitor
                title: I18n.tr("Use default wallpaper", "inherit the global wallpaper on this display")
                DButton {
                    text: I18n.tr("Reset")
                    onClicked: SessionData.setMonitorWallpaper(root.selectedScreen, "")
                }
            }

            SettingsDropdownRow {
                tab: "wallpaper"
                tags: ["matugen", "target", "monitor", "theming", "dynamic", "colors"]
                settingKey: "matugenTargetMonitor"
                visible: root.perMonitor
                text: I18n.tr("Matugen source display")
                description: I18n.tr("Theme colors come from this display's wallpaper", "matugen source display dropdown description")
                currentValue: {
                    if (!SettingsData.matugenTargetMonitor)
                        return root.displayNameForScreen(root.firstScreenName()) + " (" + I18n.tr("Default") + ")";
                    return root.displayNameForScreen(SettingsData.matugenTargetMonitor);
                }
                options: root.screenNames()
                onValueChanged: value => {
                    const screen = root.screenForDisplayName(value);
                    if (screen)
                        SettingsData.setMatugenTargetMonitor(screen);
                }
            }

            SettingsSplitRow {
                tab: "wallpaper"
                tags: ["cycling", "automatic", "rotate", "slideshow", "folder", "interval"]
                settingKey: "wallpaperCyclingEnabled"
                visible: (SessionData.wallpaperPath !== "" || root.perMonitor) && !root.perMode
                title: I18n.tr("Automatic cycling")
                subtitle: SettingsTabs.page("wallpaper_cycling")?.hint ?? ""
                checked: root.cyclingEnabled
                onNavigated: keyboard => root.parentModal?.navigateTo("wallpaper_cycling", keyboard)
                onToggled: toggled => {
                    if (root.perMonitor) {
                        SessionData.setMonitorCyclingEnabled(root.selectedScreen, toggled);
                        return;
                    }
                    SessionData.setWallpaperCyclingEnabled(toggled);
                }
            }

            SettingsDropdownRow {
                tab: "wallpaper"
                tags: ["transition", "effect", "animation", "change"]
                settingKey: "wallpaperTransition"
                resetStore: SessionData
                resetKeys: ["wallpaperTransition"]
                enableFuzzySearch: true
                text: I18n.tr("Transition", "noun, wallpaper change animation setting label")

                function getTransitionLabel(t) {
                    switch (t) {
                    case "random":
                        return I18n.tr("Random", "wallpaper transition option");
                    case "none":
                        return I18n.tr("None", "wallpaper transition option");
                    case "fade":
                        return I18n.tr("Fade", "wallpaper transition option");
                    case "wipe":
                        return I18n.tr("Wipe", "wallpaper transition option");
                    case "disc":
                        return I18n.tr("Disc", "wallpaper transition option");
                    case "stripes":
                        return I18n.tr("Stripes", "wallpaper transition option");
                    case "crosswarp":
                        return I18n.tr("Crosswarp", "wallpaper transition option");
                    case "flyeye":
                        return I18n.tr("Flyeye", "wallpaper transition option");
                    case "glass warp":
                        return I18n.tr("Glass warp", "wallpaper transition option");
                    case "heat melt":
                        return I18n.tr("Heat melt", "wallpaper transition option");
                    case "morph":
                        return I18n.tr("Morph", "wallpaper transition option");
                    case "wave warp":
                        return I18n.tr("Wave warp", "wallpaper transition option");
                    case "colour distance":
                        return I18n.tr("Colour distance", "wallpaper transition option");
                    case "dissolve":
                        return I18n.tr("Dissolve", "wallpaper transition option");
                    case "overexposure":
                        return I18n.tr("Overexposure", "wallpaper transition option");
                    case "perlin":
                        return I18n.tr("Perlin", "wallpaper transition option");
                    case "pixel fade wave":
                        return I18n.tr("Pixel fade wave", "wallpaper transition option");
                    case "soft warp fade":
                        return I18n.tr("Soft warp fade", "wallpaper transition option");
                    case "static fade":
                        return I18n.tr("Static fade", "wallpaper transition option");
                    case "bounce":
                        return I18n.tr("Bounce", "wallpaper transition option");
                    case "polar function":
                        return I18n.tr("Polar function", "wallpaper transition option");
                    case "ripple":
                        return I18n.tr("Ripple", "wallpaper transition option");
                    case "snap":
                        return I18n.tr("Snap", "wallpaper transition option");
                    case "inkwell drop":
                        return I18n.tr("Inkwell drop", "wallpaper transition option");
                    case "plasma flow":
                        return I18n.tr("Plasma flow", "wallpaper transition option");
                    case "voronoi shatter":
                        return I18n.tr("Voronoi shatter", "wallpaper transition option");
                    case "ink splash":
                        return I18n.tr("Ink splash", "wallpaper transition option");
                    case "glitch":
                        return I18n.tr("Glitch", "wallpaper transition option");
                    case "smoke":
                        return I18n.tr("Smoke", "wallpaper transition option");
                    case "crosshatch":
                        return I18n.tr("Crosshatch", "wallpaper transition option");
                    case "polka dots curtain":
                        return I18n.tr("Polka dots", "wallpaper transition option");
                    case "random squares":
                        return I18n.tr("Random squares", "wallpaper transition option");
                    case "iris bloom":
                        return I18n.tr("Iris Bloom", "wallpaper transition option");
                    case "pixelate":
                        return I18n.tr("Pixelate", "wallpaper transition option");
                    case "portal":
                        return I18n.tr("Portal", "wallpaper transition option");
                    default:
                        return t.charAt(0).toUpperCase() + t.slice(1);
                    }
                }

                currentValue: getTransitionLabel(SessionData.wallpaperTransition)
                options: [I18n.tr("Random", "wallpaper transition option")].concat(SessionData.availableWallpaperTransitions.map(t => getTransitionLabel(t)))
                onValueChanged: value => {
                    const transitionMap = {};
                    transitionMap[I18n.tr("Random", "wallpaper transition option")] = "random";
                    SessionData.availableWallpaperTransitions.forEach(t => {
                        transitionMap[getTransitionLabel(t)] = t;
                    });
                    SessionData.setWallpaperTransition(transitionMap[value] || value.toLowerCase());
                }
            }

            SettingsRow {
                visible: SessionData.wallpaperTransition === "random"
                body: Column {
                    width: parent.width
                    spacing: Theme.spacingS

                    StyledText {
                        text: I18n.tr("Include transitions")
                        font.pixelSize: Theme.fontSizeMedium
                        font.weight: Theme.fontWeightMedium
                        color: Theme.surfaceText
                    }

                    DFilterChips {
                        width: parent.width
                        multiSelect: true
                        model: SessionData.availableWallpaperTransitions.filter(t => t !== "none").map(t => ({
                                    "value": t,
                                    "label": t.replace(/\b\w/g, c => c.toUpperCase())
                                }))
                        selectedValues: SessionData.includedTransitions
                        onSelectionToggled: (index, selected) => {
                            const transition = model[index].value;
                            let included = SessionData.includedTransitions.slice();
                            if (selected && !included.includes(transition))
                                included.push(transition);
                            else if (!selected)
                                included = included.filter(t => t !== transition);
                            SessionData.includedTransitions = included;
                        }
                    }
                }
            }

            SettingsSliderRow {
                tab: "wallpaper"
                tags: ["transition", "duration", "speed", "animation"]
                settingKey: "wallpaperTransitionDuration"
                resetStore: SessionData
                resetKeys: ["wallpaperTransitionDuration"]
                visible: SessionData.wallpaperTransition !== "none"
                text: I18n.tr("Transition duration")
                minimum: 200
                maximum: 4000
                step: 100
                unit: "ms"
                value: SessionData.wallpaperTransitionDuration
                onSliderValueChanged: value => SessionData.setWallpaperTransitionDuration(value)
            }

            SettingsRow {
                visible: SessionData.wallpaperTransition !== "none"
                body: WallpaperTransitionPreview {
                    width: parent.width
                    height: width * 9 / 16
                }
            }

            SettingsNavRow {
                tab: "wallpaper"
                tags: ["lock", "screen", "background"]
                iconName: "lock"
                title: I18n.tr("Lock screen")
                hint: SettingsData.lockScreenWallpaperPath ? SettingsData.lockScreenWallpaperPath.split("/").pop() : I18n.tr("Use desktop wallpaper")
                onClicked: keyboard => {
                    SettingsSearchService.navigateToSection("lockScreenWallpaperPath");
                    root.parentModal?.navigateTo("lock_screen", keyboard);
                }
            }

            SettingsToggleRow {
                tab: "wallpaper"
                tags: ["blur", "overview", "niri"]
                settingKey: "blurWallpaperOnOverview"
                visible: CompositorService.isNiri
                text: I18n.tr("Blur on overview")
                checked: SettingsData.blurWallpaperOnOverview
                onToggled: checked => SettingsData.set("blurWallpaperOnOverview", checked)
            }
        }

        WallpaperDepthSettings {
            screenName: root.perMonitor ? root.selectedScreen : ""
            perMonitor: root.perMonitor
            fillMode: root.perMonitor ? SessionData.getMonitorWallpaperFillMode(root.selectedScreen) : SettingsData.wallpaperFillMode
            wallpaperPath: root.currentWallpaper
            wallpaperIsImage: root.wallpaperIsImage
        }
    }

    ConfirmModal {
        id: profileConfirm
    }

    FileView {
        id: layoutFile
        blockLoading: false
        onLoaded: {
            try {
                root.installLayout(JSON.parse(text()), Paths.strip(path).split("/").pop().replace(/\.json$/i, ""));
            } catch (error) {
                ToastService.showError(I18n.tr("Invalid JSON format: %1", "custom theme file error toast, %1 is the error message").arg(error.message));
            }
        }
        onLoadFailed: error => ToastService.showError(I18n.tr("Invalid wallpaper layout", "material wallpaper import error"))
    }

    LazyLoader {
        id: layoutBrowserLoader
        active: false

        FileBrowserModal {
            parentModal: root.parentModal
            browserTitle: I18n.tr("Import")
            bucket: "wallpaper"
            showHiddenFiles: true
            filters: ["*.json"]
            onAccepted: paths => root.importLayoutFile(paths[0])
        }
    }

}
