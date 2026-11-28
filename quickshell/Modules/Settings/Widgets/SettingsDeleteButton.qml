import QtQuick
import qs.Common
import qs.DCommon.Widgets

DActionButton {
    id: root
    readonly property var _pal: Theme.ofWindow(Window.window)

    property bool confirming: false

    signal deleteRequested

    iconName: confirming ? "warning" : "delete"
    iconColor: confirming ? _pal.error : _pal.surfaceVariantText
    tooltipText: confirming ? I18n.tr("Confirm Delete") : I18n.tr("Delete")

    onActiveFocusChanged: {
        if (!activeFocus)
            confirming = false;
    }
    onClicked: {
        if (!confirming) {
            confirming = true;
            return;
        }
        confirming = false;
        deleteRequested();
    }
}
