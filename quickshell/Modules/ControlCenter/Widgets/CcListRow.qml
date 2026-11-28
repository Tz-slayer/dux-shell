import QtQuick
import qs.Common
import qs.Modules.ControlCenter
import qs.Modules.Settings.Widgets

SettingsRow {
    minHeight: CcMetrics.rowHeight
    paddingH: CcMetrics.rowPaddingH
    paddingV: CcMetrics.rowPaddingV
    rowColor: CcMetrics.rowColorFor(_pal)
    iconColor: active ? _pal.accentOnSelectedContainer : _pal.surfaceText
}
