#!/usr/bin/env bash
# 测试座位：在嵌套 niri 里跑一个隔离的 dms，用来看需要像素的改动，绝不碰宿主桌面。
# 座位的运行时数据（state/config/cache/日志/截图）放在仓库外，这个脚本本身在仓库里。
#
#   dms-seat.sh start [worktree]   起座位（默认就是本脚本所在的树）
#   dms-seat.sh stop               关座位（带走座位里的 shell）
#   dms-seat.sh status             谁在跑、连的是哪个 socket、后端能力、有没有加载错误
#   dms-seat.sh shot [tag]         在座位里截一张图，打印路径
#   dms-seat.sh call <目标> <函数> [参数...]   给座位里的 shell 发 quickshell IPC
#                                例：dms-seat.sh call settings openWith wallpaper
#   dms-seat.sh spawn <command...> 在 test window 里启动一个应用
#   dms-seat.sh notify <notify-send args...> 给 test window 发测试通知
#   dms-seat.sh log [n]            尾随座位里 shell 的日志
#   dms-seat.sh new <feat>         建 worktree + 子模块 + make native，然后起座位
#   dms-seat.sh clean              删掉座位的运行时目录
#   DMS_SEAT_DIR=<dir>             换座位数据目录（默认 ~/.local/state/dms-seat）
set -uo pipefail

SCRIPT=$(realpath "${BASH_SOURCE[0]}")
REPO_ROOT=$(git -C "$(dirname "$SCRIPT")" rev-parse --show-toplevel)
SEAT=${DMS_SEAT_DIR:-"$HOME/.local/state/dms-seat"}
ENVFILE="$SEAT/seat.env"
MAIN_ROOT=/home/tz/Downloads/github/dux-shell

say() { printf '%s\n' "$*"; }
die() { printf '错误：%s\n' "$*" >&2; exit 1; }

seat_pid() {
    [[ -f "$SEAT/niri.pid" ]] || return 1
    local pid=$(cat "$SEAT/niri.pid")
    kill -0 "$pid" 2>/dev/null || return 1
    printf '%s' "$pid"
}

seat_sock() { grep -o 'IPC listening on: [^ ]*\.sock' "$SEAT/niri.log" 2>/dev/null | tail -1 | awk '{print $NF}'; }
seat_display() { grep -o 'listening on Wayland socket: wayland-[0-9]*' "$SEAT/niri.log" 2>/dev/null | tail -1 | awk '{print $NF}'; }

host_dms_env() {
    local key=$1 pid cmd value
    while IFS= read -r pid; do
        [[ -r "/proc/$pid/cmdline" && -r "/proc/$pid/environ" ]] || continue
        cmd=$(tr '\0' ' ' <"/proc/$pid/cmdline")
        [[ "$cmd" == *" qs -p "*"/quickshell"* ]] || continue
        value=$(tr '\0' '\n' <"/proc/$pid/environ" | sed -n "s/^${key}=//p" | head -1)
        if [[ -n "$value" ]]; then
            printf '%s\n' "$value"
            return 0
        fi
    done < <(pgrep -u "$(id -u)" -x dms 2>/dev/null || true)
    return 1
}

resolve_host_wayland() {
    if [[ -z "${WAYLAND_DISPLAY:-}" ]]; then
        WAYLAND_DISPLAY=$(host_dms_env WAYLAND_DISPLAY) || die "找不到宿主 DMS 的 WAYLAND_DISPLAY；请从桌面终端启动，或手动设置 WAYLAND_DISPLAY"
    fi
    if [[ -z "${XDG_RUNTIME_DIR:-}" ]]; then
        XDG_RUNTIME_DIR=$(host_dms_env XDG_RUNTIME_DIR || true)
        XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-"/run/user/$(id -u)"}
    fi
    export WAYLAND_DISPLAY XDG_RUNTIME_DIR
}

start_seat_bus() {
    local bus_info bus_pid bus_sock="$SEAT/dbus.sock"
    command -v dbus-daemon >/dev/null 2>&1 || die "test window 需要 dbus-daemon"
    stop_seat_bus
    rm -f "$bus_sock" "$SEAT/dbus.pid"
    bus_info=$(dbus-daemon --session --fork --address="unix:path=$bus_sock" --print-address=1 --print-pid=1) || die "无法启动 test window 的独立 D-Bus"
    DBUS_SESSION_BUS_ADDRESS=$(printf '%s\n' "$bus_info" | sed -n '1p')
    bus_pid=$(printf '%s\n' "$bus_info" | sed -n '2p')
    [[ -n "$DBUS_SESSION_BUS_ADDRESS" && "$bus_pid" =~ ^[0-9]+$ ]] || die "test window 的 D-Bus 返回了无效地址或 PID"
    printf '%s\n' "$bus_pid" >"$SEAT/dbus.pid"
    printf 'DBUS_ADDR=%s\nexport DBUS_SESSION_BUS_ADDRESS=%q\nDBUS_PID=%q\n' "$DBUS_SESSION_BUS_ADDRESS" "$DBUS_SESSION_BUS_ADDRESS" "$bus_pid" >>"$ENVFILE"
    export DBUS_SESSION_BUS_ADDRESS
}

stop_seat_bus() {
    local -a addrs=("unix:path=$SEAT/dbus.sock")
    local env_addr="" bus_pid=""
    if [[ -f "$ENVFILE" ]]; then
        env_addr=$(sed -n 's/^DBUS_ADDR=//p' "$ENVFILE" | tail -1)
        [[ -n "$env_addr" && "$env_addr" != *"/run/user/"* ]] && addrs+=("$env_addr")
        bus_pid=$(sed -n 's/^DBUS_PID=//p' "$ENVFILE" | tail -1)
    fi
    if [[ -z "$bus_pid" && -f "$SEAT/dbus.pid" ]]; then
        bus_pid=$(cat "$SEAT/dbus.pid" 2>/dev/null || true)
    fi

    # Terminate D-Bus activation children (xdg-desktop-portal*, gvfsd, ...) sharing this seat bus too.
    local pid env_bus addr
    local -a targets=()
    if [[ "$bus_pid" =~ ^[0-9]+$ && -r "/proc/$bus_pid/comm" ]] && [[ $(cat "/proc/$bus_pid/comm" 2>/dev/null) == "dbus-daemon" ]]; then
        targets+=("$bus_pid")
    fi
    for pdir in /proc/[0-9]*; do
        pid=${pdir#/proc/}
        [[ "$pid" == "$$" || "$pid" == "$PPID" ]] && continue
        [[ -O "$pdir" && -r "$pdir/environ" ]] || continue
        env_bus=""
        { env_bus=$(tr '\0' '\n' <"$pdir/environ" | sed -n 's/^DBUS_SESSION_BUS_ADDRESS=//p' | head -1); } 2>/dev/null || continue
        [[ -n "$env_bus" ]] || continue
        for addr in "${addrs[@]}"; do
            if [[ "$env_bus" == "$addr" || "$env_bus" == "${addr},"* ]]; then
                targets+=("$pid")
                break
            fi
        done
    done
    if [[ ${#targets[@]} -gt 0 ]]; then
        local -a uniq_targets=()
        mapfile -t uniq_targets < <(printf '%s\n' "${targets[@]}" | sort -u)
        kill "${uniq_targets[@]}" 2>/dev/null || true
        sleep 0.3
        local -a still=()
        for pid in "${uniq_targets[@]}"; do
            kill -0 "$pid" 2>/dev/null && still+=("$pid")
        done
        if [[ ${#still[@]} -gt 0 ]]; then
            kill -KILL "${still[@]}" 2>/dev/null || true
        fi
    fi
    rm -f "$SEAT/dbus.sock" "$SEAT/dbus.pid"
}

# 座位里 qs 的 pid：IPC 按 pid 找，按 -p 路径找会撞上历史残留注册而报"没有实例"。
# 宿主以 custom 模式跑时和座位共用同一条 -p 路径，所以还要核对 WAYLAND_DISPLAY：
# 只有活在座位自己 display 上的实例才是被测 shell，否则一次 call 就操作了宿主桌面。
seat_qs_pid() {
    local repo=$(sed -n 's/^REPO=//p' "$ENVFILE" 2>/dev/null | tail -1)
    [[ -n "$repo" ]] || return 1
    local disp=$(seat_display)
    [[ -n "$disp" ]] || return 1
    local pid
    for pid in $(pgrep -f "qs -p $repo/quickshell"); do
        if tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null | grep -qx "WAYLAND_DISPLAY=$disp"; then
            printf '%s\n' "$pid"
            return 0
        fi
    done
    return 1
}

# 座位隔离了 config，而深度引擎和空间资产助手装在真实 config 下，得显式指过去。
# 按这里的顺序取第一个存在的（release 优先）：不能用 ls 的输出顺序，它会按字母排序。
find_engine() {
    local candidate
    for candidate in \
        "$HOME/.local/share/dms/depthscape/bin/depthscape-engine" \
        "$HOME/Downloads/github/depthscape/bin/depthscape-engine" \
        "$HOME/Downloads/github/depthscape/engine/target/release/depthscape-engine" \
        "$HOME/.config/dms/plugins/depthscape/bin/depthscape-engine" \
        "$HOME/.config/dms/plugins/depthscape/engine/target/release/depthscape-engine" \
        "$HOME/Downloads/github/depthscape/engine/target/debug/depthscape-engine" \
        "$HOME/.config/dms/plugins/depthscape/engine/target/debug/depthscape-engine"; do
        [[ -x "$candidate" ]] && { printf '%s\n' "$candidate"; return 0; }
    done
    return 0
}

validate_repo() {
    local repo=$1
    [[ -f "$repo/quickshell/shell.qml" ]] || die "$repo 不像 dms 工作树（缺 quickshell/shell.qml）"
    if [[ ! -e "$repo/dux-qml-common/DCommon" ]]; then
        say "子模块没初始化，补：git submodule update --init dux-qml-common"
        git -C "$repo" submodule update --init dux-qml-common >/dev/null || die "子模块初始化失败"
    fi
    if [[ ! -e "$repo/quickshell/native/Depthscape/SandTransition/libdepthscape_sandtransition.so" || ! -e "$repo/quickshell/native/Depthscape/Spatial3D/libdepthscape_spatial3d.so" ]]; then
        say "native 模块缺失，编：make native"
        make -C "$repo" native >/dev/null || die "make native 失败"
    fi
    if [[ ! -x "$repo/core/bin/dms" ]]; then
        say "二进制缺失，编：make"
        make -C "$repo" >/dev/null || die "make 失败"
    fi
}

cmd_start() {
    local repo=${1:-$REPO_ROOT}
    repo=$(cd "$repo" && pwd) || die "$repo 不存在"
    resolve_host_wayland
    validate_repo "$repo"
    if pid=$(seat_pid); then
        die "座位已经在跑（niri pid $pid）。先 $SCRIPT stop"
    fi

    mkdir -p "$SEAT/state" "$SEAT/cache" "$SEAT/config/dms"
    # Clean any stale D-Bus / portal daemons from a prior crashed or window-closed seat before overwriting seat.env.
    stop_seat_bus
    printf 'REPO=%q\n' "$repo" >"$ENVFILE"
    start_seat_bus

    local engine helper=""
    engine=$(find_engine)
    if [[ -n "$engine" ]]; then
        helper=$(dirname "$engine")/depthscape-spatial-assets
        [[ -x "$helper" ]] || helper=""
        say "深度引擎：$engine"
    else
        say "注意：没找到 depthscape 引擎，座位里景深/空间会显示 unavailable。"
    fi
    printf 'ENGINE=%s\nHELPER=%s\n' "$engine" "$helper" >"$SEAT/engine.env"

    # 座位自己的 niri 配置：窗口化嵌套，不 spawn 宿主任何东西。
    # KDL 里参数必须是字符串，裸标识符会解析失败。
    # 裸 niri 会把 shell 的设置浮窗平铺成半栏（<700px 触发紧凑模式），浮动还原自然尺寸；
    # 启动热键浮层在无人值守的座位里永远没人按键关掉，跳过。
    cat >"$SEAT/config.kdl" <<EOF
screenshot-path "$SEAT/seat-%Y%m%d-%H%M%S.png"
spawn-at-startup "$SCRIPT" "shell"
binds {
    Mod+Shift+Q { quit; }
}
hotkey-overlay {
    skip-at-startup true
}
window-rule {
    match app-id="dev.duxlabs.shell" title="Settings"
    open-floating true
}
EOF

    : >"$SEAT/niri.log"
    nohup env -u NIRI_SOCKET niri -c "$SEAT/config.kdl" >"$SEAT/niri.log" 2>&1 &
    echo $! >"$SEAT/niri.pid"
    disown
    sleep 3
    if ! kill -0 "$(cat "$SEAT/niri.pid")" 2>/dev/null; then
        rm -f "$SEAT/niri.pid"
        stop_seat_bus
        die "座位 niri 没起来，看 $SEAT/niri.log"
    fi
    if [[ -z "$(seat_sock)" ]]; then
        kill "$(cat "$SEAT/niri.pid")" 2>/dev/null || true
        rm -f "$SEAT/niri.pid"
        stop_seat_bus
        die "座位 niri 起来了但没写出 socket，看 $SEAT/niri.log"
    fi
    say "座位已起：niri pid $(cat "$SEAT/niri.pid")，UI=$repo/quickshell，数据目录=$SEAT"
    say "窗口在你当前桌面上。停止：$SCRIPT stop"
    cmd_status
}

# 座位里的 shell：由 niri 的 spawn-at-startup 拉起。display 和 niri socket 一律从座位
# 自己的日志解析，绝不继承调用者环境——否则会连到宿主的 niri IPC，座位里一次点击
# 就会操作你的真实桌面。
cmd_shell() {
    [[ -f "$ENVFILE" ]] || die "缺 $ENVFILE，先跑 $SCRIPT start"
    # shellcheck disable=SC1090
    source "$ENVFILE"
    [[ -f "$SEAT/engine.env" ]] && source "$SEAT/engine.env"

    local disp sock
    disp=$(seat_display)
    sock=$(seat_sock)
    if [[ -z "$disp" || -z "$sock" || ! -S "$sock" ]]; then
        die "座位 niri 没在跑（日志里没有可用 socket）"
    fi

    cp -n "$HOME/.config/dms/settings.json" "$SEAT/config/dms/settings.json" 2>/dev/null
    export XDG_CONFIG_HOME="$SEAT/config"
    export XDG_STATE_HOME="$SEAT/state"
    export XDG_CACHE_HOME="$SEAT/cache"
    export WAYLAND_DISPLAY="$disp"
    export NIRI_SOCKET="$sock"
    [[ -n "${ENGINE:-}" ]] && export DEPTHSCAPE_ENGINE="$ENGINE"
    [[ -n "${HELPER:-}" ]] && export DEPTHSCAPE_SPATIAL_HELPER="$HELPER"

    echo "--- start $(date -Is) repo=$REPO display=$WAYLAND_DISPLAY niri=$NIRI_SOCKET" >>"$SEAT/shell.log"
    exec "$REPO/core/bin/dms" run -c "$REPO/quickshell" >>"$SEAT/shell.log" 2>&1
}

cmd_stop() {
    local pid sock
    if ! pid=$(seat_pid); then
        stop_seat_bus
        say "座位没在跑。"
        return 0
    fi
    sock=$(seat_sock)
    if [[ -n "$sock" && -S "$sock" ]]; then
        NIRI_SOCKET="$sock" niri msg action quit 2>/dev/null || kill "$pid"
    else
        kill "$pid"
    fi
    sleep 2
    kill -0 "$pid" 2>/dev/null && kill "$pid" 2>/dev/null
    rm -f "$SEAT/niri.pid"
    # 只匹配座位里起的 shell：宿主跑的是 /usr/bin/dms，宽模式会误报宿主的 qs。
    # niri 退出时座位 shell 偶尔会留下后端的锁，锁按 WAYLAND_DISPLAY 判定，
    # 不杀干净下一个座位就会拒绝启动（"dms already running for this session"）。
    local stray=$(pgrep -f 'core/bin/dms run -c' | tr '\n' ' ')
    if [[ -n "$stray" ]]; then
        say "座位 shell 还在，收掉：$stray"
        kill $stray 2>/dev/null
        sleep 2
        stray=$(pgrep -f 'core/bin/dms run -c' | tr '\n' ' ')
        [[ -n "$stray" ]] && say "还活着，要清就 kill 这几个 pid：$stray" || say "座位已关，无残留。"
    else
        say "座位已关，无残留。"
    fi
    stop_seat_bus
}

cmd_spawn() {
    [[ $# -gt 0 ]] || die "用法：$SCRIPT spawn <command...>"
    local sock
    sock=$(seat_sock)
    [[ -n "$sock" && -S "$sock" ]] || die "test window 没在跑"
    NIRI_SOCKET="$sock" niri msg action spawn -- "$@"
}

cmd_notify() {
    [[ -f "$ENVFILE" ]] || die "test window 没启动；先运行 $SCRIPT start"
    seat_pid >/dev/null || die "test window 没启动；先运行 $SCRIPT start"
    # shellcheck disable=SC1090
    source "$ENVFILE"
    [[ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]] || die "test window 缺少独立 D-Bus 地址"
    command -v notify-send >/dev/null 2>&1 || die "notify 需要 notify-send"
    notify-send "$@"
}

cmd_status() {
    local pid sock disp repo caps
    if ! pid=$(seat_pid); then
        say "座位：没在跑（数据目录 $SEAT）"
        return 0
    fi
    sock=$(seat_sock)
    disp=$(seat_display)
    repo=$(sed -n 's/^REPO=//p' "$ENVFILE" 2>/dev/null | tail -1)
    say "座位 niri pid : $pid"
    say "wayland display: ${disp:-?}"
    say "niri socket    : ${sock:-?} $([[ -n "$sock" && -S "$sock" ]] && echo "(存在)" || echo "(缺失！)")"
    say "被测 UI        : ${repo:-?}/quickshell"
    pgrep -f 'core/bin/dms run -c' >/dev/null 2>&1 && say "座位 shell      : $(pgrep -af 'core/bin/dms run -c' | grep -v eval | head -1)"
    caps=$(grep -a "Ready! Capabilities" "$SEAT/shell.log" 2>/dev/null | tail -1 | sed 's/.*Capabilities: //')
    say "后端能力       : ${caps:-（日志里还没有）}"
    grep -aE "Failed to load configuration|is not a type" "$SEAT/shell.log" 2>/dev/null | tail -2 | sed 's/^/加载错误       : /' || true
}

cmd_shot() {
    local tag=${1:-shot} sock f out
    sock=$(seat_sock)
    [[ -n "$sock" && -S "$sock" ]] || die "座位没在跑"
    NIRI_SOCKET="$sock" niri msg action screenshot-screen -d true >/dev/null 2>&1 || die "截图失败"
    sleep 1
    f=$(ls -t "$SEAT"/seat-*.png 2>/dev/null | head -1)
    [[ -n "$f" ]] || die "没找到截图文件"
    out="$SEAT/$tag-$(date +%H%M%S).png"
    mv -f "$f" "$out"
    printf '%s\n' "$out"
}

# 对座位里的 shell 发 quickshell IPC，只走座位自己的 qs pid，绝不碰宿主的实例。
# 例：dms-seat.sh call settings openWith wallpaper
cmd_call() {
    local pid=$(seat_qs_pid)
    [[ -n "$pid" ]] || die "座位没在跑"
    qs ipc --pid "$pid" call "$@"
}

cmd_new() {
    local feat=${1:-} repo
    [[ -n "$feat" ]] || die "用法：$SCRIPT new <功能名>"
    repo=$(dirname "$MAIN_ROOT")/dux-"$feat"
    [[ -d "$repo" ]] || git -C "$MAIN_ROOT" worktree add "$repo" -b "feat/$feat" custom || die "worktree 创建失败"
    cmd_start "$repo"
}

cmd_clean() {
    cmd_stop
    rm -rf "$SEAT/state" "$SEAT/cache" "$SEAT/config" "$SEAT"/*.png "$SEAT"/*.log "$SEAT/seat.env" "$SEAT/engine.env" "$SEAT/config.kdl"
    say "座位运行时目录已清空（$SEAT）。宿主 ~/.config/dms 和 ~/.local/state/dms 没动。"
}

case "${1:-}" in
    start) shift; cmd_start "${1:-}" ;;
    stop) cmd_stop ;;
    status) cmd_status ;;
    shot) shift; cmd_shot "${1:-shot}" ;;
    call) shift; cmd_call "$@" ;;
    spawn) shift; cmd_spawn "$@" ;;
    notify) shift; cmd_notify "$@" ;;
    log) shift; tail -n "${1:-40}" -f "$SEAT/shell.log" ;;
    new) shift; cmd_new "${1:-}" ;;
    clean) cmd_clean ;;
    shell) cmd_shell ;;
    *) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print } /^set / { exit }' "$SCRIPT"; exit 1 ;;
esac
