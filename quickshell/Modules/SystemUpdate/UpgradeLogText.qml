import QtQuick
import qs.Common
import qs.DCommon.Widgets
import "../../Common/UpgradeLog.js" as UpgradeLog

StyledText {
    readonly property var _pal: Theme.ofWindow(Window.window)
    property var lines: []
    property string placeholder: ""

    readonly property var kindColors: ({
            header: _pal.primary.toString(),
            section: _pal.secondary.toString(),
            counter: _pal.tertiary.toString(),
            name: _pal.primary.toString(),
            dim: _pal.surfaceVariantText.toString(),
            error: _pal.error.toString(),
            warning: _pal.warning.toString(),
            success: _pal.success.toString()
        })

    text: placeholder ? UpgradeLog.escape(placeholder) : UpgradeLog.markup(lines, kindColors)
    textFormat: Text.StyledText
    font.family: Theme.monoFontFamily
    font.pixelSize: Theme.fontSizeSmall
    color: _pal.onSurface
    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
}
