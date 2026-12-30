import QtQuick
import qs.Common
import qs.Services
import qs.Modules.BuiltinDesktopPlugins
import qs.Modules.Lock.Widgets
import "../../Common/SpatialTransform.js" as SpatialTransform

Loader {
    id: root

    required property string pluginId
    required property DesktopWidgetGeometry geometry
    property string instanceId: ""
    property var instanceData: null
    property var screen: null
    property bool lockScreen: false
    property var lockHost: null
    property bool editMode: false
    property bool persistDefaults: true

    readonly property bool isInstance: instanceId !== "" && instanceData !== null
    readonly property string ownerPluginId: {
        const idx = pluginId.indexOf(":");
        return idx > 0 ? pluginId.slice(0, idx) : pluginId;
    }
    readonly property var activeComponent: {
        switch (pluginId) {
        case "desktopClock":
            return Qt.createComponent("../BuiltinDesktopPlugins/DesktopClockWidget.qml");
        case "systemMonitor":
            return Qt.createComponent("../BuiltinDesktopPlugins/SystemMonitorWidget.qml");
        case "desktopLyrics":
            return desktopLyricsComponent;
        case "lockDate":
            return lockDateComponent;
        case "lockAuth":
            return lockAuthComponent;
        case "lockNotifications":
            return lockNotificationsComponent;
        case "lockStatus":
            return lockStatusComponent;
        case "lockPower":
            return lockPowerComponent;
        case "greeterSession":
            return greeterSessionComponent;
        }
        return PluginService.pluginDesktopComponents[pluginId] ?? null;
    }
    readonly property real contentMinWidth: item?.minWidth ?? 100
    readonly property real contentMinHeight: item?.minHeight ?? 100
    readonly property bool contentForceSquare: item?.forceSquare ?? false
    readonly property real contentAspectRatio: item?.aspectRatio ?? (contentForceSquare ? 1 : 0)
    readonly property bool contentResizable: item?.resizable ?? true
    readonly property var spatialContract: root.lockScreen ? SpatialTransform.resolveSpatialContract({}) : SpatialTransform.resolveSpatialContract({
        spatialCapabilities: item?.spatialCapabilities,
        spatialActiveMode: item?.spatialActiveMode,
        spatialSelfManaged: item?.spatialSelfManaged,
        supportsSpatialQuad: item?.supportsSpatialQuad ?? false,
        spatialEditMode: item?.spatialEditMode ?? "quad"
    })
    readonly property var contentSpatialCapabilities: spatialContract.capabilities
    readonly property bool contentSupports2dSpatial: spatialContract.supports2d
    readonly property bool contentSupports3dSpatial: spatialContract.supports3d
    readonly property string contentSpatialActiveMode: spatialContract.activeMode
    readonly property bool contentSpatialSelfManaged: spatialContract.selfManaged
    readonly property bool contentSupportsSpatialQuad: spatialContract.hasAny
    readonly property var contentSpatialQuadPreview: item?.spatialQuadPreview ?? null
    readonly property string contentSpatialEditMode: spatialContract.editMode
    readonly property var contentSpatialCubePreview: item?.spatialCubePreview ?? null
    readonly property real contentDefaultWidth: item?.defaultWidth ?? ((item?.implicitWidth ?? 0) > 0 ? item.implicitWidth : 280)
    readonly property real contentDefaultHeight: item?.defaultHeight ?? ((item?.implicitHeight ?? 0) > 0 ? item.implicitHeight : 180)
    readonly property bool acceptsKeyboardFocus: item?.acceptsKeyboardFocus ?? false

    property Component desktopLyricsComponent: Component {
        DesktopLyricsWidget {}
    }

    property Component lockDateComponent: Component {
        LockDateWidget {}
    }

    property Component lockAuthComponent: Component {
        LockAuthWidget {}
    }

    property Component lockNotificationsComponent: Component {
        LockNotificationsWidget {}
    }

    property Component lockStatusComponent: Component {
        LockStatusWidget {}
    }

    property Component lockPowerComponent: Component {
        LockPowerWidget {}
    }

    property Component greeterSessionComponent: Component {
        GreeterSessionWidget {}
    }

    onInstanceDataChanged: {
        if (!item || item.instanceData === undefined)
            return;
        item.instanceData = instanceData;
    }

    sourceComponent: activeComponent

    QtObject {
        id: instanceScopedPluginService
        readonly property bool hostManagedDesktopPlacementSettings: true
        readonly property var availablePlugins: PluginService.availablePlugins
        readonly property var loadedPlugins: PluginService.loadedPlugins
        readonly property var pluginDesktopComponents: PluginService.pluginDesktopComponents

        signal pluginDataChanged(string pluginId)
        signal pluginLoaded(string pluginId)
        signal pluginUnloaded(string pluginId)

        function loadPluginData(pluginId, key, defaultValue) {
            const cfg = root.instanceData?.config;
            if (cfg && key in cfg)
                return cfg[key];
            return SettingsData.getPluginSetting(root.ownerPluginId, key, defaultValue);
        }

        function savePluginData(pluginId, key, value) {
            if (!root.instanceId)
                return false;
            var updates = {};
            updates[key] = value;
            SettingsData.updateDesktopWidgetInstanceConfig(root.instanceId, updates);
            Qt.callLater(() => pluginDataChanged(root.ownerPluginId));
            return true;
        }

        function getPluginVariants(pluginId) {
            return PluginService.getPluginVariants(pluginId);
        }

        function isPluginLoaded(pluginId) {
            return PluginService.isPluginLoaded(pluginId);
        }
    }

    onLoaded: {
        if (!item)
            return;
        if (item.pluginService !== undefined)
            item.pluginService = instanceScopedPluginService;
        if (item.pluginId !== undefined)
            item.pluginId = root.ownerPluginId;
        if (item.instanceId !== undefined)
            item.instanceId = root.instanceId;
        if (item.instanceData !== undefined)
            item.instanceData = root.instanceData;
        if (item.lockScreen !== undefined)
            item.lockScreen = root.lockScreen;
        if (item.lockHost !== undefined)
            item.lockHost = root.lockHost;
        if (item.editMode !== undefined)
            item.editMode = Qt.binding(() => root.editMode);
        if (root.persistDefaults)
            geometry.saveDefaultGeometry(item.defaultWidth ?? item.widgetWidth ?? 280, item.defaultHeight ?? item.widgetHeight ?? 180);
        if (item.widgetWidth !== undefined)
            item.widgetWidth = Qt.binding(() => root.width);
        if (item.widgetHeight !== undefined)
            item.widgetHeight = Qt.binding(() => root.height);
        if (item.screen !== undefined)
            item.screen = Qt.binding(() => root.screen);
        if (item.requestResize !== undefined)
            item.requestResize = geometry.requestResize;
        if (item.clearResize !== undefined)
            item.clearResize = geometry.clearResize;
    }
}
