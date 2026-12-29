This file is more of a quick reference so I know what to account for before next releases.

# Custom branch (local, not upstream)

Work on `custom` only. Upstream's sections below stay untouched, so a merge conflicts
in this one block and nowhere else.

## Features
- core: restored upstream Go backend (`e8b7204a3` base; full C++20 snapshot archived on `cpp-backend`) with custom features ported to Go: `qtruntimeembed` local `/usr/local/lib/libdux-qt-runtime.so.0` override (`SubsurfaceWindow`), `wallpaper.glowMask` edge glow mask/cache, `depthscape` engine/spatial IPC (`depthscape.*`, `depthscape.spatial`), `lyrics` DuxMusic observation client (`duxmusic.go`) + `lyrics.choices`/`lyrics.choose`, `configprofile` `desktopLyrics` widget registration, and Niri floating/fullscreen + Hyprland `SnapTargets` in `dms screenshot`.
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

## Popout regression repair (2026-12-08)
- Restored upstream `DPopout`/`DPopoutHost`, connected surface descriptors and
  frame blur geometry: animated DLayer caching, blur/clip/shadow tracking and
  deferred open/focus sequencing. Removed startup bulk warmup and permanent
  popout retention; restored Dash's synchronous outer Loader. Kept delayed Wi-Fi
  scans, delayed notification bookkeeping and the Settings reopen cache.
- Fixed Dock magnification's allocation feedback loop by using unexpanded
  geometry as its input. Deferred the bar overflow Loader's unload until the
  close-signal stack returns, cancelling that unload on reopen. A worktree-only,
  env-gated manual probe reproduced 13 binding warnings and one invalid close
  context before the fix, and zero of either afterward; probes were removed.
- Replaced four `flatMap` calls in desktop-widget screen migration because the
  QML JS engine does not support them. Added real Qt-engine regression tests;
  Node-only tests had missed this incompatibility. Existing screen ownership,
  widget placement, custom clock thickness and layer composition are preserved.
- Corrected C++ `network.vpn.plugins`, `profiles` and `active` to return arrays,
  matching upstream and the QML consumers; added empty/non-empty IPC coverage.
  VPNService also accepts the legacy wrapper during upgrades without a backend
  restart, filtering malformed plugin entries and extensions.
- Compared the original local strategy, repaired strategy and official QML in
  sequential nested niri seats with identical C++ backend/runtime, private state
  and a common top-bar configuration. Captured native render/presentation traces
  for cold and repeated Control Center, Dash and Clipboard open/close operations.
  This controls the QML comparison; it is not a stock-Go-backend benchmark or a
  measurement of host GPU, HDR, fractional scaling or multiple displays.
- Confirmed the custom clock and visualizer preview render in the seat after
  mapping only its private widget preferences/positions from DP-3 to winit.
  No host settings were changed and no host process was restarted.
- Validation: build, 66 C++ tests, 41 Qt tests, 38 lock tests and JS logic suite
  passed. Strict full-tree/touched-file lint still reports pre-existing/upstream
  static warnings; the user authorized nested tests after baseline confirmation.
  Logs, screenshots and comparison data: ~/.local/state/dux-popout-20261208/.

## Upstream merges
- 2026-12-21: merged `763ed5844..e8b7204a3` (209 upstream commits) from
  `upstream/master`, which reports `v2.3-beta`. Reused the resolved v2.2.1
  integration and the saved Dec 8 working-tree merge. Master adds the system
  monitor rate width fix and disables the v2.2 release banner.
- Retained the C++ backend, desktop widget layers and persisted geometry,
  timed lyrics, wallpaper/Spine modules, shared 3D clock and spinner, blur
  settling, and Wayland subsurfaces. Moved the runtime submodule and build
  target to `dux-qt-runtime`; the C++ launcher still accepts the previous
  library name. The two submodule gitlinks include local custom commits.
- Preserved upstream lock-clock auto placement and restored persisted
  widget sizes and minimum widths. The input-method service accepts both C++
  and upstream list responses for installed methods and addons. Regenerated
  the settings search index.
- Ported the remaining `v2.2`/`v2.3-beta` C++ backend additions (`kApiVersion = 47`):
  `firewall` (`firewalld`/`ufw`), Hyprland app global shortcuts, `wlr-output-power`
  DPMS CLI, `autostart` CLI, app plugin installation in `RegistryManager`,
  non-region screenshot annotation/trimming, browser/Discord theme generation,
  wired IPv4/IPv6 and dual-band network info, staged `rpm-ostree` update checks,
  and `dux-icons` discovery without a standalone generator binary. Fixed the
  `DIdleSurface.qml` `boundsSupported` binding loop by probing `inputOnly` once
  in `Component.onCompleted`.
- Validation: root build (`make`), native modules (`make native`), 91 C++ tests
  (`make -C core test`), 39 lock tests, 41 Qt tests, JS logic suite (`make test-qml`),
  `test_spine_runtime`, and nested niri seat startup/settings IPC/screenshots
  passed with API v47 and zero `DIdleSurface` or `SubsurfaceWindow` errors.
  `make lint-qml` still reports pre-existing/upstream static warnings. The live
  desktop remains on its prior source tree.
- Working-tree integration of `82c5ef530..763ed5844` (97 upstream commits,
  through 2026-12-07), with the existing uncommitted wallpaper glow, Spine,
  audio analysis and desktop widget changes retained. No commit or deployment.
- Resolution notes for this integration:
  - Kept the C++ backend and removed obsolete Go source/build targets; ported
    applicable IPC changes rather than restoring upstream's Go runtime.
    Added multi-file clipboard copy/cut (GNOME/KDE offers), fcitx5 owner tracking,
    loaded addon state and asynchronous restart; portal icon-theme revisions,
    bounded write-echo tracking and portal restart recovery; cursor nominal sizes;
    VPN uuidOrName parameter compatibility; IPC API version 46.
  - Dux Icons: retain a C++ backend and use the optional `dux-icons` executable
    only when generating its theme, rather than upstream's in-process Go package.
    Generation is cached by palette/options/generator mtime and publishes from
    staging; a missing or failing generator is reported. Glass/own-tile/highlight/
    initials/shadow/finish-strength settings are forwarded. Upstream's per-app
    source-color/cutout tile extraction remains unavailable in this C++ adapter.
  - Backend differences retained: this C++ branch uses NetworkManager, not iwd,
    and has no built-in browser VPN login helper; those Go-only fixes do not add
    these missing backends. Tailscale already uses its Unix LocalAPI without the
    Go dependency. Fontconfig startup cache rebuilding and Bubble Tea installer
    flows do not exist here: the C++ installer installs the greeter package but
    does not auto-configure greetd or resume immutable-image installation; finish
    setup with `dms-greeter install`. Screenshot layout already reads xdg-output logical
    positions; no additional long-lived layout listener was added.
  - Combined dashboard dock editing and island OSD updates with local popout
    retention, desktop widget layers and wallpaper source composition.
  - Kept word-timed lyrics, translation and vocal anchors while adding upstream
    lyric attribution.
  - Adopted shared settings controls; retained custom clock thickness, window
    blur settling and Wayland subsurfaces in both shared modules.
  - Retained guarded upstream-quickshell fallbacks for optional fork APIs.
  - Regenerated the settings search index after restoring local settings.
  - Validation: root build, native modules, shader compilation, 65 C++ tests,
    36 Qt logic tests, 38 lock tests, 764 JS tests, shared QML tests and 18 runtime
    tests passed. Strict full-tree and per-file qmllint were run but remain
    failing on pre-existing/upstream static warnings, confirmed with independent
    original-HEAD and pure-upstream snapshots. New tooltip warnings were fixed.
    Subsequent nested-seat validation is recorded in the popout repair above.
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
