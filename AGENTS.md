## What is this?

DMS is an open-source desktop shell for Wayland compositors on linux, built to work with many compositors.

## Repo Structure

- core/ - Go. `cmd/dms` runs quickshell, CLI utilities, and the unix socket server the UI depends on. `cmd/duxinstall` is a separate installer TUI.
- quickshell/ - the entire UI: Common/ (singletons, Theme, settings), Services/ (system and core access), Modules/ (bar, dock, lock, ...), Modals/, Widgets/ (shell-specific widgets and deprecated Dank* shims), PLUGINS/, translations/
- dux-qml-common/ - submodule of shared QML widgets
- dux-qt-base/ - submodule, the quickshell runtime fork. By default `dms qs` dlopens an installed libdux-qt-base.so.0, next to `dms` or in the system library dirs (a dux-qt-base package), and fails without one; `dms run --qs-child` (DMS_QS_CHILD=1) runs the UI on upstream `qs` instead. QTBASE=1 makes core/Makefile build it with cmake into core/build and embed it in `dms` (withqtbase tag); distro packages instead depend on the dux-qt-base package. The QML must keep loading on upstream quickshell: fork-only pragmas and window properties are warnings or guarded assignments, never bindings.
- docs/, distro/ - IPC and theme docs, packaging

## Rules

- Keep it simple.
- Do not edit code in response to a question.
- Never commit, push, or open a PR unless asked.
- Point out glaring issues we missed.
- The shell runs 24/7. Audit every change for idle CPU, extra processes, timers, and retained memory.
- `core` and `quickshell` share the socket protocol. Changing one means checking the other.
- QML uses Theme tokens, never hardcoded colors, spacing, or constants.
- Use the D* widgets from qs.DCommon.Widgets (DListView, DFlickable, and so on) instead of raw ListView/Flickable/ScrollView. The Dank* names in Widgets/ are deprecated shims.
- User-facing text goes through I18n.tr(). Reuse catalog terms. Never edit translation catalogs.
- Guard clauses, early returns.
- Comment only what the code cannot say: a non-obvious why, a trap, a workaround. Never narrate what the code does or restate a name. Keep it to a line or two, and delete useless or paragraph comments you come across.
- Do not edit generated code. Mocks come from mockery.
- No library for a simple problem. Use a modern one for a complex, common problem.

## Tests

- A test must fail on the broken code. Otherwise do not write it.
- No useless tests: "main.go contains func main()", defaults, "it instantiates", behavior the change didn't touch.
- QML tests must be fast. Call logic directly, load the smallest component, no fixed delays or animation waits, few meaningful assertions over a matrix.
- Tests cover `.js` modules, functions of `Services/` and `Common/` singletons, and IPC handlers. Never load, slice or mock anything under `Modules/`, `Modals/` or `Widgets/`, and never spawn a compositor, display server or shell. Those tests only ever broke on UI tweaks.

## Connections vs bound properties

- In per-item or per-screen components (delegates, bar widgets, popout and modal hosts, OSDs), no `Connections` for `on<Prop>Changed` handlers.
- Source in the same file: put the handler on it.
- Source outside (singleton, loader item, delegate parent): bind to a typed readonly property, never `var`, and handle that.
- Keep `Connections` for plain signals, hand-emitted change signals (`SettingsData.barConfigsChanged()`), constant-pointer targets, reassignable targets, and per-frame `var` sources.
- A bound handler fires once at creation if the initial value differs from the type default, and never on a same-value write. Convert only idempotent bodies. `enabled:` conditions become a guard inside the handler.
- Singletons under Services/ and Common/ keep their `Connections`.

## Commit Messages

`area: short lowercase explanation`, for example `network: report wifi state from the associated adapter`. Description only if required, in simple language.

---

Everything below this marker is local to the `custom` branch of this checkout.
Upstream's sections above stay verbatim, so a merge conflicts only in this
trailing block.

## Local branch (custom)

### Where testing happens

Upstream's `## Tests` keeps the automated suite away from compositors, display
servers and the shell, and that still holds. Manual checking is a different
thing: it runs in a nested seat, never on the host desktop. The host is the daily
driver and the shell runs 24/7, so no `systemctl --user restart dms.service`, no
`dms-switch` flip, no edit of `~/.local/state/dms/session.json`, and no shell
restart just to observe behaviour.

The nested compositor window used for manual visual checks is the **test window**.
Start it with `quickshell/scripts/dms-seat.sh start`, stop it with
`quickshell/scripts/dms-seat.sh stop`, and capture it with
`quickshell/scripts/dms-seat.sh shot`. It uses the current checkout with an
isolated DMS config/state and D-Bus session. Use `dms-seat.sh spawn <command...>`
to open an app in it and `dms-seat.sh notify <notify-send args...>` to send a
notification to the test window.

### Gates

Pass these before anything needs pixels; the seat is only for what pixels can
prove.

~~~bash
make                  # build, and refresh the embedded UI copy
make lint-qml         # QML lint over the shell entrypoints
make test-qml         # qmltestrunner suites plus the node .test.mjs logic suite
make -C core test     # Go tests
~~~

Two checks the Makefile does not cover, both local habits worth keeping: lint each
touched QML file on its own (`qmllint --ignore-settings -W 2 -I <tooling VFS> -I
/usr/lib/qt6/qml <file>`, since the entrypoint lint never reaches it), and compile
shaders with `qsb` when a `.glsl`/`.frag` changed. Settings QML also needs
`python3 quickshell/translations/extract_settings_index.py`, whose output is
committed.

### Test workspace

Develop each feature in its own worktree and run that worktree in a nested
compositor seat with private state. The seat is a nested niri — the same
compositor the host runs, so the niri integration paths stay under test. Drive it
with the seat script; do not hand-assemble the commands:

~~~bash
quickshell/scripts/dms-seat.sh new <feat>        # worktree + submodule + make native, then start the seat
quickshell/scripts/dms-seat.sh start [worktree]  # seat for a tree; defaults to this checkout
quickshell/scripts/dms-seat.sh status | shot | call | log | stop | clean
~~~

- The script is versioned here; its runtime data (state, config, cache, logs, screenshots, pid) goes to `~/.local/state/dms-seat`, never into the repo, so a seat leaves no dirty worktree and cannot clobber the host's `~/.config/dms`. `DMS_SEAT_DIR` overrides it.
- The seat starts niri windowed (`--session` is never passed), under `nohup` so it outlives the command that launched it, and runs the shell under test as `core/bin/dms run -c <worktree>/quickshell`.
- The seat resolves its own `WAYLAND_DISPLAY` and `NIRI_SOCKET` from its niri log and refuses to start without them. Never inherit those from a caller's environment: doing so wires the seat to the host compositor's IPC, and one click in the seat then operates the real desktop.
- Isolate `XDG_CONFIG_HOME` too: `SettingsData` persists to `<config>/dms/settings.json`, so a seat sharing the real config dir writes its test toggles into the host's settings.
- `dms` needs the `run` subcommand; bare `dms -c <dir>` only prints the CLI help. The CLI dials `dms-<pid>.sock` by scanning the runtime dir without display scoping, so never use it against a seat — send the request to the seat's own socket instead.
- `-c` / `DMS_SHELL_DIR` selects the UI tree and `QML_IMPORT_PATH` is injected by the launcher, so a worktree needs no install and no sudo. The instance lock is scoped by `WAYLAND_DISPLAY`, the quickshell IPC socket by PID, and the niri socket by display and PID (`niri.<display>.<pid>.sock`), so the test instance coexists with the running shell.
- A worktree is not runnable until the submodule init and `make native`: the Depthscape `.so` modules are untracked build outputs. The script checks and builds both.
- Capture pixels with `dms-seat.sh shot <tag>` (niri's own capture, no screenshot tool installed). A still frame cannot prove motion: measure pointer-driven effects by sweeping the value in a worktree-only probe and diffing frames, not by looking at one capture.
- Drive the seat UI with `dms-seat.sh call <target> <fn> [args]`, e.g. `call settings openWith wallpaper`. It dials the seat's own `qs` pid; `qs -p <path>` reads stale registrations and reports "no running instances".
- The seat cannot prove: real GPU frame cost, fractional scaling, HDR, multi-monitor behaviour, exclusive zones against the real panel layout, and anything systemd owns. When a change genuinely needs the host desktop, state what to check, why the seat cannot show it, and get an explicit go-ahead first; restore whatever was flipped.
- Close the seat with `stop` when the check ends and never leave a second shell running. Only ever kill processes matching `core/bin/dms run -c` — the host runs `/usr/bin/dms`, and a broad pattern can match its `qs` process.
- Temporary probes (extra windows, `IpcHandler` hooks, forced settings, sweep timers) belong in the worktree, are env-gated, and are reverted before committing.

### Repository and branches

- Official repository: https://github.com/duxlabs-dev/dux-shell.git
- Local checkout: /home/tz/Downloads/github/dux-shell
- upstream: official Dux Shell history
- custom: local customizations
- A personal fork is optional; it is not required for local maintenance.

If the checkout was cloned with the official remote named origin, rename it once:

~~~bash
git remote rename origin upstream
git fetch upstream --tags
~~~

Create custom from the exact official tag or commit that matches the installed version. Do not base it on an unrelated older release:

~~~bash
git switch --create custom <official tag or commit>
~~~

### Local changes

- Make and commit local changes only on custom.
- Keep commits small and focused so upstream updates are easier to merge.
- Message format is upstream's `## Commit Messages` rule above; nothing local is added to it.
- Never commit or push unless the user explicitly asks.

### Plugin settings layout

- Follow Quick Capture's layout: group related settings into titled cards; use compact tabs when there are enough categories to need them.
- Prefer native Dux Shell settings components, theme tokens, and interaction styles. Show dependent options only when relevant.
- Use clear labels and units. Omit obvious descriptions; put necessary details in a tooltip or a short contextual note. Make global defaults and per-widget settings distinct.
- Every configurable option must have an accessible way to reset it to its default, including persisted per-widget overrides. A group reset may be offered in addition. Native plugin settings controls do not all provide reset actions, so add one where needed.

Recommended Git helpers:

~~~bash
git config merge.conflictstyle diff3
git config rerere.enabled true
~~~

These preserve useful three-way context and reuse previously resolved conflicts. They do not replace testing.

### Updating from upstream

When the official repository fixes a bug or publishes an update:

~~~bash
cd /home/tz/Downloads/github/dux-shell
git fetch upstream --tags
git switch custom
git merge <new official tag or commit>
~~~

If conflicts occur, inspect them with git status and git diff, then ask AI to perform a three-way merge while preserving the intent of the local customization and the upstream fix. Review the result manually, then finish the merge:

~~~bash
git add <resolved files>
git commit
~~~

Abort an update that should not be applied:

~~~bash
git merge --abort
~~~

### Verification before switching

Run the Gates above, then check on the live desktop that Dux Shell starts, the bar/widgets/keybindings work, and the local customization still works. `CHANGELOG.MD` records which upstream commits are merged and how each conflict was resolved — read it before merging, and add to it after. If the change affects the Go backend or another compiled component, build and install the custom package/binary; `DMS_SHELL_DIR` only switches the QML/UI source tree.

### dms-switch

dms-switch controls the runtime source; it does not change Git branches.

- dms-switch custom: run the local custom UI/source or custom build.
- dms-switch official: remove the custom override and return to the system-installed official version.
- dms-switch status: show the active mode.

The custom UI source directory is:

~~~text
/home/tz/Downloads/github/dux-shell/quickshell
~~~

After changing a systemd user drop-in, reload and restart the user service. If the custom version fails, immediately run dms-switch official, then diagnose the branch separately.
