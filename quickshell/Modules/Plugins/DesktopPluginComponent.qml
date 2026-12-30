import QtQuick
import qs.Common

Item {
    id: root
    property var pluginService: null
    property string pluginId: ""
    property string instanceId: ""
    property var instanceData: null
    property var screen: null
    property bool lockScreen: false
    property var lockHost: null
    property bool editMode: false

    property real widgetWidth: 200
    property real widgetHeight: 200
    property real minWidth: 100
    property real minHeight: 100
    property real defaultWidth: implicitWidth > 0 ? implicitWidth : 280
    property real defaultHeight: implicitHeight > 0 ? implicitHeight : 180
    property bool forceSquare: false
    property real aspectRatio: forceSquare ? 1 : 0
    property bool resizable: true
    property var spatialCapabilities: []
    property string spatialActiveMode: ""
    property var spatialSelfManaged: null
    property bool supportsSpatialQuad: false
    property string spatialEditMode: "quad"
    property var spatialCubePreview: null
    property bool acceptsKeyboardFocus: false

    property var requestResize: null
    property var clearResize: null

    readonly property bool isInstance: instanceId !== "" && instanceData !== null
    readonly property var instanceConfig: instanceData?.config ?? {}

    property var pluginData: isInstance ? instanceConfig : _globalPluginData
    property var _globalPluginData: ({})

    Component.onCompleted: loadPluginData()
    onPluginServiceChanged: loadPluginData()
    onPluginIdChanged: loadPluginData()
    onInstanceDataChanged: {
        if (isInstance)
            Qt.callLater(() => {
                pluginData = instanceConfig;
            });
    }

    Connections {
        target: pluginService
        enabled: pluginService !== null

        function onPluginDataChanged(changedPluginId) {
            if (changedPluginId !== pluginId)
                return;
            loadPluginData();
        }
    }

    function loadPluginData() {
        if (!pluginService || !pluginId) {
            _globalPluginData = {};
            return;
        }
        if (isInstance) {
            pluginData = instanceConfig;
            return;
        }
        _globalPluginData = SettingsData.getPluginSettingsForPlugin(pluginId);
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
