# dms-backend (C++20 / Scheme A)

Incremental C++20 backend refactoring of `core/`, designed around **Scheme A** (`Qt6Core` + `Qt6Network` + `Qt6DBus` event loop combined with `yyjson`, `sqlite3`, `wayland-client`, and native Linux C libraries).

## Tech Stack & Design Decisions (Referencing Noctalia)

While [Noctalia](https://github.com/noctalia-dev/noctalia) dropped Qt entirely in favor of pure C++23 + Meson + `sdbus-c++` + `wayland-client` + `nlohmann_json`, DMS runs `quickshell/` on Qt 6 (`dux-qt-runtime` or upstream `qs`). Scheme A keeps the daemon strictly headless (`Qt6Core`/`Network`/`DBus` only — zero `Qt6Gui`/`Qml`) while borrowing Noctalia's performance practices:

- **Zero-GC, event-driven daemon**: single `QCoreApplication` event loop + `QSocketNotifier` on non-blocking file descriptors (`wl_display`, `libevdev`, `inotify`, Wayland clipboard pipes) instead of per-device polling goroutines.
- **Fast JSON wire path (`yyjson`)**: avoids `QJsonDocument` UTF-16 conversion and DOM heap churn on large IPC payloads (`dgop`, `clipboard`, `network`, subscriptions).
- **Non-blocking async IPC replies**: `IpcServer::respondAsync` lets `QNetworkAccessManager` (`weather`) and `QProcess` (`matugen`) finish asynchronously without blocking the event loop and drops replies safely if the client disconnects.
- **Single-serialization broadcast & backpressure**: `IpcServer::publishEvent` serializes an event once per tick across N subscribers and caps writes beyond `maxWriteBacklogBytes` so stalled clients cannot leak memory in a 24/7 session.
- **Lowered-priority `/proc` sampling**: `dgop::LowPrioWorker` pins `/proc` reads (`open` + stack buffers + `std::from_chars`) to a `nice(+10)` worker thread.
- **SQLite3 WAL persistence**: `clipboard` and `wellbeing` use SQLite3 WAL with prepared statements instead of full-file JSON rewrites.
- **Process separation for `run`**: `dms-backend run` supervises `dms-backend serve` via `PR_SET_PDEATHSIG` while loading `libdux-qt-runtime.so.0` (`dqb_main`) or `--qs-child` on the main thread, keeping `Qt6Gui`/`Qt6Qml` out of the backend daemon.

## Current Module Parity

| Module | Status | Notes |
| --- | --- | --- |
| `ipc` (`ping`, `getServerInfo`, `shell.ready`, `subscribe`, async reply) | Implemented | API v41 wire-compatible NDJSON framing + backpressure |
| `dgop` (`dgop.meta`, `dgop.modules`, `dgop.hardware`, `dgop.gpu`, `dgop.process`) | Implemented | Stack-buffered `/proc` + `/sys` + `statvfs`, `LowPrioWorker` (`nice +10`) |
| `brightness` (`getState`, `setBrightness`, `increment`, `decrement`, `rescan`, `brightness.update`) | Implemented | `/sys/class/{backlight,leds}` + `logind` D-Bus + debounced broadcasts |
| `evdev` (`evdev.getState`, `evdev` push) | Implemented | `libevdev` + `inotify` via `QSocketNotifier` |
| `loginctl` (`getState`, `lock`, `unlock`, `activate`, hints, sleep/idle inhibitors, `lockerReady`) | Implemented | `org.freedesktop.login1` via `Qt6DBus` + FD inhibitor lifecycle |
| `freedesktop` (`getState`, `accounts.*`, `settings.getColorScheme`, `ScreenSaver` D-Bus service) | Implemented | `AccountsService` + portal `color-scheme` + `ScreenSaver` + `loginctl` lock bridge |
| `mime` (`getDefault`, `setDefault`, `setDefaults`, `appsForMime`, `handlersForMime`, `queryDefaults`, `invalidate`) | Implemented | Pure C++ XDG `mimeapps.list` + `.desktop` + `QMimeDatabase` |
| `drives` (`drives.list`) | Implemented | `/sys/block` + `/proc/self/mountinfo` + block `queue` metadata |
| `wayland` / `wlroutput` (`gamma.*`, `wlroutput.getState`, `applyConfiguration`, `testConfiguration`) | Implemented | `wayland-scanner` codegen over single `WlSharedContext` + `memfd_create` gamma LUT |
| `clipboard` (`getState`, `getHistory`, `store`, `copy`, `search`, `pinEntry`, `getConfig`, `setConfig`, etc.) | Implemented | SQLite3 WAL + `ext_data_control_v1` Wayland clipboard |
| `bluez` (`getState`, `startDiscovery`, `stopDiscovery`, `setPowered`, `togglePowered`, `pair`, `connect`, `disconnect`, `trust`, `remove`) | Implemented | `org.bluez` ObjectManager/Adapter1/Device1 via `Qt6DBus` |
| `network` (`getState`, `wifi.{scan,networks,connect,forget,setAutoconnect,enable,disable,toggle}`, `ethernet.{connect,disconnect}`, `preference.set`, `vpn.*`, `hotspot.*`, `qrcode-content`, `credentials.*`) | Implemented | `org.freedesktop.NetworkManager` via `Qt6DBus` |
| `apppicker` / `browser` (`apppicker.open`, `browser.open`, `browser.open_requested`) | Implemented | Broadcasts picker events to subscribed QML shell instances |
| `notifyactions` (`notify.send`, `notify.watchAction`) | Implemented | `org.freedesktop.Notifications` + `ActionInvoked` launcher |
| `fcitx5` (`currentIM`, `getGroups`, `getGroup`, `setGroup`, `addGroup`, `renameGroup`, `removeGroup`, `availableIMs`, `getAddons`, `setAddonEnabled`) | Implemented | `org.fcitx.Fcitx5` `Controller1` via `Qt6DBus` |
| `wellbeing` (`getState`, `setState`, `setLimits`, `summary`, `clear`) | Implemented | SQLite3 WAL daily/per-app usage + suspend-gap guard + limit alerts |
| `thememode` (`theme.auto.*`) | Implemented | Single-shot `QTimer` schedule transitions + `theme.auto` push |
| `wallpaper` (`getState`, `setConfig`, `trigger`, `list`, `suggestFolders`, `folderListed`, `folderOf`) | Implemented | Scheduled rotation + recursive wallpaper directory scanner |
| `location` (`location.getState`, `location` subscription) | Implemented | Lazy `org.freedesktop.GeoClue2` D-Bus watcher |
| `tailscale` (`getStatus`, `refresh`, `connect`, `disconnect`, `setExitNode`, `setAllowLanAccess`) | Implemented | Direct HTTP/1.1 LocalAPI over `/var/run/tailscale/tailscaled.sock` |
| `weather` (`weather.get`) | Implemented | Async `QNetworkAccessManager` Open-Meteo client + 5-min coordinate cache |
| `matugen` (`matugen.queue`, `matugen.status`) | Implemented | Single-flight / latest-wins async `QProcess` runner |
| `dbus` (`call`, `getProperty`, `setProperty`, `getAllProperties`, `introspect`, `listNames`, `subscribe`, `unsubscribe`) | Implemented | Session/system D-Bus RPC & signal subscription bridge |
| `files` (`userDirs`, `stat`, `watch`, `list`, `unwatch`, `mkdir`, `rename`, `trash`, `thumbnail`) | Implemented | `QFileSystemWatcher` batch events + XDG Trash (`.trashinfo`) |
| `plugins` / `registries` / `themes` (`list`, `listInstalled`, `install`, `uninstall`, `update`, `search`, `add`, `remove`) | Implemented | Path-safe IDs, `registries.json`, local cache + `git clone` |
| `cups` (`getPrinters`, `getJobs`, `pausePrinter`, `resumePrinter`, `cancelJob`, `purgeJobs`, `acceptJobs`, `rejectJobs`, `printTestPage`) | Implemented | Direct `libcups` IPP operations + `"cups"` subscription |
| `lyrics` (`lyrics.get`) | Implemented | `[mm:ss.xx]` LRC parser, local `.lrc` sidecar + JSON cache, async `lrclib.net` |
| `sysupdate` (`getState`, `refresh`, `upgrade`, `cancel`, `acquire`, `release`, `releases`, `repoStatus`, `setInterval`) | Implemented | Distro update runner (`checkupdates`/`flatpak`/etc.), hold-gated scheduler |
| `launcher` / CLI (`serve`, `debug-srv`, `run`, `version`, `ping`, `call`, `completion`, `brightness`, `clipboard`, `notify`, `qr`, `dank16`, `randr`, `dpms`, `doctor`, `ipc`, `backup`, `kill`, `restart`, `systemd`, `open`, `trash`, `plugins`, `themes`, `color`, `screenshot`, `keybinds`, `windowrules`, `greeter`, `update`) | Implemented | `dlopen("libdux-qt-runtime.so.0")` -> `dqb_main`, `libqrencode`, Base16, diagnostics |
| `trayrecovery` (`TrayRecoveryManager`) | Implemented | `org.kde.StatusNotifierWatcher` recovery on owner change & sleep/wake |
| `duxinstall` (`duxinstall` binary) | Implemented | Distro detection, headless CLI flags, interactive terminal selection |

## Build, Test & Sanitizer Commands

```bash
cmake -S core -B core/build -GNinja -DCMAKE_BUILD_TYPE=Release
cmake --build core/build
ctest --test-dir core/build --output-on-failure

# Or via Makefile:
make
make -C core test
make -C core test-asan
make -C core bench
```
