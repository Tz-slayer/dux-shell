import QtQuick
import qs.Common
import qs.Modules.Plugins
import qs.DCommon.Widgets

BasePill {
    id: root

    property bool isActive: false

    content: Component {
        Item {
            readonly property var _pal: Theme.ofWindow(Window.window)
            implicitWidth: icon.width
            implicitHeight: root.contentThickness

            DIcon {
                id: icon
                anchors.centerIn: parent
                name: "power_settings_new"
                size: Theme.barIconSize(root.barThickness, undefined, root.barConfig?.maximizeWidgetIcons, root.barConfig?.iconScale)
                color: _pal.widgetIconColor
            }
        }
    }
}
