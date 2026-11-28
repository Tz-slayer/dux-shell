import QtQuick
import qs.Common
import qs.DCommon.Widgets as Shared

Shared.DMaterialWallpaper {
    readonly property var _pal: Theme.ofWindow(Window.window)
    palette: _pal.wallpaperPalette()
}
