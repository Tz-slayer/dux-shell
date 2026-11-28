pragma Singleton

import QtQuick
import Quickshell
import qs.Common
import qs.Services
import "./SettingsContext.js" as SettingsContext
import "./settings/DockConfig.js" as DockConfig

Singleton {
    id: root

    property string activeScreenName: ""
    readonly property var activeScreens: ShellLayout.realScreens.length > 0 ? ShellLayout.realScreens : Quickshell.screens
    readonly property var activeScreen: {
        const screens = activeScreens;
        if (!screens || screens.length === 0)
            return null;
        return screens.find(screen => screen?.name === activeScreenName) ?? CompositorService.getFocusedScreen() ?? screens[0] ?? null;
    }
    readonly property string activeScreenDisplayName: activeScreen ? SettingsData.getScreenDisplayName(activeScreen) : ""

    property string selectedBarId: "default"
    property string selectedWallpaperScreen: ""
    property string selectedWallpaperFolder: ""
    readonly property string selectedWallpaperFolderTitle: WallpaperLibraryService.folderName(selectedWallpaperFolder)
    // Which dock the Dock hub pages are editing.
    property string dockHubSelection: ""
    // Set only while the widget settings page is showing a dock-hosted widget; empty means bar-hosted.
    property string selectedDockId: ""
    property string selectedDockWidgetId: ""
    property string selectedDesktopWidgetId: ""
    property string selectedWidgetSection: ""
    property int selectedWidgetIndex: -1
    property string selectedWidgetTitle: ""
    property string selectedWidgetDescription: ""
    property string selectedWidgetIcon: ""
    property string selectedFcitx5Addon: ""
    property string selectedFcitx5AddonTitle: ""
    property string selectedFcitx5SubAddon: ""
    property string selectedFcitx5SubAddonTitle: ""

    function screenDisplayNames() {
        const screens = activeScreens;
        const names = [];
        for (let i = 0; i < screens.length; i++)
            names.push(SettingsContext.displayNameForScreen(screens[i], screens, SettingsData.displayNameMode));
        return names;
    }

    function screenForDisplayName(displayName) {
        return SettingsContext.screenNameForDisplayName(displayName, activeScreens, SettingsData.displayNameMode);
    }

    function displayNameForScreen(screenName) {
        const screen = activeScreens.find(candidate => candidate?.name === screenName) ?? null;
        if (!screen)
            return I18n.tr("No displays");
        return SettingsContext.displayNameForScreen(screen, activeScreens, SettingsData.displayNameMode);
    }

    function syncForScreen(context) {
        const screens = activeScreens;
        const targetName = SettingsContext.normalizeScreenName(context, screens, CompositorService.getFocusedScreenName());
        const targetScreen = screens.find(screen => screen?.name === targetName) ?? null;
        const preferredBarId = (context && typeof context === "object" && context.barId) ? context.barId : "";
        const preferredDockId = (context && typeof context === "object" && context.dockId) ? context.dockId : "";

        activeScreenName = targetName;
        selectedWallpaperScreen = targetName;
        selectedBarId = SettingsContext.resolveBarIdForScreen(
            SettingsData.barConfigs,
            targetScreen,
            preferredBarId,
            (cfg, screen) => SettingsData.barConfigCoversScreen(cfg, screen)
        );
        dockHubSelection = SettingsContext.resolveDockIdForScreen(
            SettingsData.dockConfigs,
            targetScreen,
            preferredDockId,
            screen => SettingsData.dockConfigForScreen(screen),
            (screen, prefs) => SettingsData.isScreenInPreferences(screen, prefs)
        );
        normalizeSelectedBar();
    }

    function ensureScreenContext() {
        const screens = activeScreens;
        if (screens.length === 0)
            return;
        if (!screens.some(screen => screen?.name === activeScreenName))
            syncForScreen(null);
    }

    function splitSelectedBarForActiveScreen() {
        const screen = activeScreen;
        const current = SettingsData.getBarConfig(selectedBarId);
        if (!screen || !current || SettingsData.isIslandBarConfig(current) || SettingsData.edgeBarConfigCount >= 4)
            return "";
        const screens = activeScreens;
        const remaining = SettingsContext.remainingScreenPreferences(
            current.screenPreferences,
            screen,
            screens,
            SettingsData.displayNameMode,
            (candidate, prefs) => SettingsData.isScreenInPreferences(candidate, prefs)
        );
        if (remaining.length === 0)
            return "";
        const targetPrefs = SettingsContext.singleScreenPreferences(screen, screens, SettingsData.displayNameMode);
        if (targetPrefs.length === 0)
            return "";

        SettingsData.updateBarConfig(current.id, {
            screenPreferences: remaining,
            showOnLastDisplay: false
        });
        const newId = "bar" + Date.now();
        const clone = Object.assign(JSON.parse(JSON.stringify(current)), {
            id: newId,
            name: (current.name || "Bar") + " (" + SettingsContext.displayNameForScreen(screen, screens, SettingsData.displayNameMode) + ")",
            screenPreferences: targetPrefs,
            showOnLastDisplay: false,
            hideOnLastDisplay: false
        });
        delete clone.island;
        delete clone.dot;
        SettingsData.stripIslandWidget(clone);
        SettingsData.addBarConfig(clone);
        selectedBarId = newId;
        return newId;
    }

    function splitSelectedDockForActiveScreen() {
        const screen = activeScreen;
        const current = SettingsData.getDockConfig(dockHubSelection);
        if (!screen || !current)
            return "";
        const screens = activeScreens;
        const remaining = SettingsContext.remainingScreenPreferences(
            current.screenPreferences,
            screen,
            screens,
            SettingsData.displayNameMode,
            (candidate, prefs) => SettingsData.isScreenInPreferences(candidate, prefs)
        );
        if (remaining.length === 0)
            return "";
        const targetPrefs = SettingsContext.singleScreenPreferences(screen, screens, SettingsData.displayNameMode);
        if (targetPrefs.length === 0)
            return "";

        SettingsData.updateDockConfig(current.id, {
            screenPreferences: remaining
        });
        const newId = "dock_" + Date.now();
        const clone = DockConfig.normalize([Object.assign(JSON.parse(JSON.stringify(current)), {
                id: newId,
                name: (current.name || "Dock") + " (" + SettingsContext.displayNameForScreen(screen, screens, SettingsData.displayNameMode) + ")",
                screenPreferences: targetPrefs
            })])[0];
        if (!clone)
            return "";
        SettingsData.dockConfigs = SettingsData.dockConfigs.concat([clone]);
        SettingsData.saveSettings();
        dockHubSelection = newId;
        return newId;
    }

    // The dot has its own page, so bar selection never lands on it.
    function normalizeSelectedBar() {
        const config = SettingsData.getBarConfig(selectedBarId);
        if (config && !SettingsData.isDotBarConfig(config))
            return;
        selectedBarId = SettingsData.barConfigs.find(cfg => !SettingsData.isDotBarConfig(cfg))?.id ?? "default";
    }

    Connections {
        target: SettingsData

        function onBarConfigsChanged() {
            root.normalizeSelectedBar();
        }
    }

    Connections {
        target: ShellLayout

        function onRealScreensChanged() {
            root.ensureScreenContext();
        }
    }
}
