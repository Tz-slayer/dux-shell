This file is more of a quick reference so I know what to account for before next releases.

# Custom branch (local, not upstream)

Work on `custom` only. Upstream's sections below stay untouched, so a merge conflicts
in this one block and nowhere else.

## Features
- core: replaced the entire Go backend (`core/cmd`, `core/internal`, `core/pkg`, `go.mod`, `go.sum`) with a C++20 implementation (`Qt6Core`/`Qt6Network`/`Qt6DBus` + `yyjson` + `sqlite3` + `wayland-client` + CMake/Ninja/CTest) producing `core/bin/dms` and `core/bin/duxinstall`; `dms run` keeps `BackendRuntime` in `MAINPID` for `systemd` `Type=notify` (`NotifyAccess=main`), forks `dms qs` for QML, and installs shared `libdux-qt-base.so.0` when built with `QTBASE=1`.
- wallpaper: native depth and spatial effects were removed in `709d4cae9`;
  these effects are intended to be maintained as a plugin.
- wallpaper: 43 transitions beyond upstream's 7 - skwd ports, nine of them native
  sand particle ones; searchable and collapsible include list, preview over two
  random built-in material wallpapers - `73a798126`..`973b65ed3`
- media: yrc/sub-line synced lyrics with translation and pronunciation. The dash
  card takes upstream's `LyricsLine`; the desktop widget keeps `LyricsVocal`
- wallpaper: wallpaper and its widgets blurred in one pass - `285ca38e9`
- launcher: long highlighted names stay inside their row and tile - `66a05141e`
- desktop widgets: editor edge guides snap to screen bounds instead of a 24px inset, allowing widgets to sit flush against display edges - `WidgetEditItem.qml`
- wayland & core (`dux-qt-base`, `core/src/launcher/qtbase_runner.cpp`): added `Quickshell.Wayland.SubsurfaceWindow` and `Quickshell.subsurfaceSupported` in `dux-qt-base` (`src/wayland/subsurface/`, `src/core/qmlglobal.{hpp,cpp}`) with z-ordered `desync` `wl_subsurface` stacking and live `applyRestack()`; updated `findQtBaseLibrary` so `/usr/local/lib/libdux-qt-base.so.0` overrides `/usr/lib` under `/usr/bin/dms`
- wallpaper & background layer: unified `Wallpaper` (`z: -1000`), `background`-layer desktop widgets, and background plugin subsurfaces per screen under one `inputOnly` `PanelWindow` (`dms:background` via `Services/BackgroundLayerHost.qml` and `Modules/BackgroundLayerRoot.qml`, keeping `PanelWindow` fallbacks on upstream `quickshell`), plus `^dms:background$` `place-within-backdrop` generation in `Services/NiriService.qml`
- desktop widgets & layers UI: added Z-order controls with adjacent neighbor labels in `DesktopContextMenu.qml`, edit mode (`DesktopWidgetGridHint.qml`, `WidgetEditLayer.qml`, `WidgetEditorOverlay.qml`), and instance settings (`DesktopWidgetInstanceSettings.qml`); refactored desktop edit mode (`DesktopWidgetLayer.qml`, `DesktopWidgetEditor.qml`, `WidgetEditLayer.qml`, `WidgetEditItem.qml`) so live widgets remain rendered in their real Wayland layers/z-order while the `Overlay` editor supplies chrome, hover outlines, grid/snap guides, and live drag/resize overrides (`DesktopWidgetGeometry.qml`); replaced the legacy group/reorder section in `DesktopWidgetsTab.qml` with unified `Layers` management and minimap preview (`DesktopLayerManager.qml`, `DesktopLayerMinimap.qml`) across `Settings → Desktop widgets` and Edit Mode (`DashEditControls.qml`), featuring collapsible `Overlay`/`Bottom`/`Background` sections, full `DesktopWidgetInstanceCard` inline actions (settings, toggle, duplicate, confirm-delete), drag-to-reorder Z-ordering, cross-layer drops, and persisted user-editable `Background` stacking across widgets and background plugin subsurfaces (`SettingsData.desktopBackgroundStackOrder`, `BackgroundLayerHost.stackZFor`, `Common/WidgetZOrder.js`)
- clock & popouts (`dux-qml-common`, `quickshell/`): preserved custom 3D clock thickness (`DClockWidget.qml`, `DAnalogClock.qml`, `DClockFace.qml`); optimized popout open/motion latency (`ConnectedModeState.qml`, `ConnectedSurfaceDescriptor.js` motion-only fast path, `WindowBlur.qml` single-apply settle, `DPopoutHost.qml`/`DPopout.qml`/`NotificationCenterPopout.qml`/`PopoutService.qml`)
- testing: nested niri seat per worktree, private state and config -
  `quickshell/scripts/dms-seat.sh`

## Upstream merges
- v2.0.0-174 (`43f8510eb`), then -208 and -234 (`95d08e865`, `3beea642d`, 60
  commits).
- `e09c2b068..82c5ef530` (268 upstream commits, `settings: move the bar opacity override to the bar's page (#4196)`).
- Conflicts and how they were resolved:
  - `Modules/WallpaperBackground.qml`: the merge retained both wallpaper widget
    and video rendering; the native depth wallpaper widget layer was later removed.
  - lyrics: upstream replaced the dash renderer with `LyricsLine.qml` and deleted
    `LyricsVocal.qml`/`MediaSourceGroup.qml`. Kept `LyricsVocal` for the widget,
    re-homed its toggle into `Modules/DDash/Media/BentoChrome.qml`. Auto-merge
    silently dropped `part.cues` and `wordTiming()` from
    `Services/LyricsController.qml` - grep the consumers after every merge, do not
    trust the auto-merge.
  - `core/`: kept the C++20 implementation instead of upstream Go (`core/internal`, `core/cmd`, `core/pkg`) while porting upstream additions (`rfkill`, `globalshortcuts`, `network_ext`, `profile_commands`, `iconfolders`, and `core/assets/embedded/`).
  - theme & edge glow: dropped local EdgeGlow shaders/previews and multi-display independent theme/bar/dock config (`SettingsContext.js`, `ThemePalette.qml`), aligning `Theme.qml`, settings tabs, and `dux-qml-common` (`140e4c2dc`) with upstream's unified theme architecture while keeping custom clock thickness.
  - desktop widgets: preserved `DesktopWidgetLayer.qml` (`Scope` + `Variants`), `BackgroundLayerHost` subsurface stacking, `DesktopWidgetInstanceSettings.qml` layers/z-order/aspect lock, and `WidgetEditorOverlay.qml` (`#309` overlay guard) across upstream desktop widget updates.
  - `translations/settings_search_index.json`: regenerated with
    `extract_settings_index.py`.

# Next
- notifications: timed per-app popup mutes (1h / 4h) from the notification context menu
- Go core migrated to dankgo (shared log/paths/errdefs/ipc/shellapp)
- Quickshell UI embedded in the dms binary, -c / DMS_SHELL_DIR override - breaking for setups relying on ~/.config/quickshell/dms auto-discovery (XDG search removed)
- release binaries + all -git packages build with withshell; sockets/pidfiles/env names unchanged, IPC APIVersion 28 wire-compatible
- -git packages (AUR dms-shell-git, fedora, opensuse, void, debian, ubuntu) no longer install /usr/share/quickshell/dms; dms greeter install falls back to the embedded UI when the greeter package is present
- ping over the socket returns {"pong":true} instead of "pong"
- startup: embedded UI resolution is keyed by build-time .dankrev (no per-start content hashing)

# 1.5.0
- Overhauled shadows
- App ID changed to com.danklinux.dms - breaking for window rules
- Greeter stuff
- Terminal mux
- Locale overrides
- new neovim theming

# 1.4.0

- Overhauled system monitor, graphs, styling
- dbus API for plugins, KDEConnect
- new dank16 algorithm
- launcher actions, customize env, args, name, icon
- launcher v2 - omega stuff, GIF search, supa powerful
- dock on bar
- window rule manager, with IPC - #TODO verify RTL layout (niri only)

# 1.2.0

- Added clipboard and clipboard history integration
- Added swipe to dismiss notification popups and from center
- Added paste from clipboard history view - requires wtype
- Optimize surface damage of OSD & Toast
- Add monitor configurator (niri, Hyprland, MangoWC)
- **BREAKING** ghostty theme changed to ~/.config/ghostty/themes/danktheme
  - requires intervention and doc update
- Added desktop widget plugins
  - dev guidance available
  - builtin clock & dgop widgets
  - new IPC targets
- Initial RTL support/i18n
- Theme registry
- Notification persistence & history
- **BREAKING** vscode theme needs re-installed
- dms doctor cmd
- niri/hypr/mango gaps/window/border overrides
- settings search
- notification display ops on lock screen
