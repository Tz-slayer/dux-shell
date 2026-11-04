This file is more of a quick reference so I know what to account for before next releases.

# Custom branch (local, not upstream)

Work on `custom` only. Upstream's sections below stay untouched, so a merge conflicts
in this one block and nowhere else.

## Features
- wallpaper: depthscape depth + spatial (pointer parallax) as native services and
  settings, not a plugin - `Services/WallpaperDepth.qml`,
  `Modules/Settings/Widgets/WallpaperDepthSettings.qml`
- wallpaper: a video wallpaper forbids depth and spatial, gated at the service
  accessors so controller, analysis, mask and loaders all fall off - `7465ebb93`
- wallpaper: 43 transitions beyond upstream's 7 - skwd ports, nine of them native
  sand particle ones; searchable and collapsible include list, preview over two
  random built-in material wallpapers - `73a798126`..`973b65ed3`
- media: yrc/sub-line synced lyrics with translation and pronunciation. The dash
  card takes upstream's `LyricsLine`; the desktop widget keeps `LyricsVocal`
- notifications: edge glow light when a popup presents - `3c68dcbae`
- notifications: edge glow reworked as five per-style shaders (shimmer, sweep,
  stardust, iridescent, neon) on the side edges with island-following
  placement, published island anchors, and a live settings preview over a
  blurred material wallpaper - `Modules/Notifications/EdgeGlow/`,
  `Modules/Settings/Widgets/EdgeGlowStylePreview.qml`
- wallpaper: wallpaper and its widgets blurred in one pass - `285ca38e9`
- launcher: long highlighted names stay inside their row and tile - `66a05141e`
- testing: nested niri seat per worktree, private state and config -
  `quickshell/scripts/dms-seat.sh`

## Upstream merges
- v2.0.0-174 (`43f8510eb`), then -208 and -234 (`95d08e865`, `3beea642d`, 60
  commits). `custom` now carries everything upstream has.
- Conflicts and how they were resolved:
  - `Modules/WallpaperBackground.qml`: `renderActive` is the union of our
    `wallpaperWidgets.hasVisibleWidgets` and upstream's `videoRendering`; drop
    either side and the render loop sleeps on a live animation.
  - lyrics: upstream replaced the dash renderer with `LyricsLine.qml` and deleted
    `LyricsVocal.qml`/`MediaSourceGroup.qml`. Kept `LyricsVocal` for the widget,
    re-homed its toggle into `Modules/DDash/Media/BentoChrome.qml`. Auto-merge
    silently dropped `part.cues` and `wordTiming()` from
    `Services/LyricsController.qml` - grep the consumers after every merge, do not
    trust the auto-merge.
  - `core/internal/server/router.go` and `server.go`: union of upstream's drives
    prefix with our lyrics context closure; the socket protocol is shared with
    `quickshell`, so check both sides.
  - `translations/settings_search_index.json`: regenerate with
    `extract_settings_index.py`, then re-add the local entries (edge glow).
- Open gap: the depth card is invisible to settings search because its root is a
  `Column`, which `extract_settings_index.py` skips.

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
