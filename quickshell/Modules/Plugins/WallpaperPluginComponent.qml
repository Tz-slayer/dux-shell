pragma ComponentBehavior: Bound

import QtQuick
import qs.Common
import qs.Modules

// Base component for `"wallpaper"` surface plugins. Inherits WallpaperSourceBase so
// plugins integrate uniformly with Overview pause/blur, fullscreen pause, and pointer routing.
WallpaperSourceBase {
    id: root

    property var pluginService: null
    property string pluginId: ""
    property var pluginData: ({})

    // Convenience aliases matching Wallpaper/Desktop plugin conventions
    readonly property var screenData: root.modelData
    readonly property bool playing: root.playbackAllowed

    // Safe defaults for interactive/animated wallpaper plugins; plugins may override bindings
    contentReady: true
    allowsDepthEffects: false
    pausesOnFullscreen: true
    wantsBlurOverlay: true

    Component.onCompleted: loadPluginData()
    onPluginServiceChanged: loadPluginData()
    onPluginIdChanged: loadPluginData()

    Connections {
        target: root.pluginService
        enabled: root.pluginService !== null

        function onPluginDataChanged(changedPluginId) {
            if (changedPluginId !== root.pluginId)
                return;
            root.loadPluginData();
        }
    }

    function loadPluginData() {
        if (!pluginService || !pluginId) {
            pluginData = {};
            return;
        }
        pluginData = SettingsData.getPluginSettingsForPlugin(pluginId);
    }

    function getData(key, defaultValue) {
        if (!pluginService || !pluginId)
            return defaultValue;
        return pluginService.loadPluginData(pluginId, key, defaultValue);
    }

    function setData(key, value) {
        if (!pluginService || !pluginId)
            return;
        pluginService.savePluginData(pluginId, key, value);
    }
}
