## What is this?

DMS is an open-source desktop shell for Wayland compositors on linux, built to work with many compositors.

## Repo Structure

- core/ - Go. `cmd/dms` runs quickshell, CLI utilities, and the unix socket server the UI depends on. `cmd/duxinstall` is a separate installer TUI.
- quickshell/ - the entire UI: Common/ (singletons, Theme, settings), Services/ (system and core access), Modules/ (bar, dock, lock, ...), Modals/, Widgets/ (shell-specific widgets and deprecated Dank* shims), PLUGINS/, translations/
- dux-qml-common/ - submodule of shared QML widgets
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
## Local custom branch workflow

This repository is maintained locally with a custom Dux Shell branch. Keep the official repository as the upstream source and keep local changes on the custom branch.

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
- Use the repository's existing commit-message convention: area: short lowercase explanation.
- Never commit or push unless the user explicitly asks.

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

Before applying the custom branch to the live desktop:

~~~bash
make
make lint-qml
~~~

Run relevant tests when available. Also verify that Dux Shell starts, the bar/widgets/keybindings work, and the local customization still works. If the change affects the Go backend or another compiled component, build and install the custom package/binary; DMS_SHELL_DIR only switches the QML/UI source tree.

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
