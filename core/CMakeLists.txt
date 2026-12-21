cmake_minimum_required(VERSION 3.20)
project(dms-backend-cpp VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

option(DMS_BUILD_TESTS "Build unit, integration, and contract tests" ON)
option(DMS_BUILD_BENCH "Build IPC and sampling performance benchmarks" ON)
option(DMS_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(NOT DMS_ENABLE_ASAN)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT DMS_IPO_SUPPORTED OUTPUT DMS_IPO_ERROR)
    if(DMS_IPO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
    add_compile_options($<$<CONFIG:Release>:-ffunction-sections> $<$<CONFIG:Release>:-fdata-sections>)
    add_link_options($<$<CONFIG:Release>:LINKER:--gc-sections>)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network DBus)
find_package(PkgConfig REQUIRED)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

pkg_check_modules(YYJSON REQUIRED IMPORTED_TARGET yyjson)
pkg_check_modules(LIBEVDEV REQUIRED IMPORTED_TARGET libevdev)
pkg_check_modules(LIBUDEV REQUIRED IMPORTED_TARGET libudev)
pkg_check_modules(SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(CUPS REQUIRED IMPORTED_TARGET cups)
pkg_check_modules(QRENCODE REQUIRED IMPORTED_TARGET libqrencode)
pkg_check_modules(LIBPNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(LIBJPEG REQUIRED IMPORTED_TARGET libjpeg)

set(WL_PROTO_XML_DIR "${CMAKE_CURRENT_SOURCE_DIR}/proto/xml")
set(WL_PROTO_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/protocols")
file(MAKE_DIRECTORY "${WL_PROTO_OUT_DIR}")

function(dms_add_wl_protocol OUT_SRCS XML_NAME STEM)
    set(XML_PATH "${WL_PROTO_XML_DIR}/${XML_NAME}")
    set(HDR "${WL_PROTO_OUT_DIR}/${STEM}-client-protocol.h")
    set(SRC "${WL_PROTO_OUT_DIR}/${STEM}-protocol.c")
    add_custom_command(
        OUTPUT "${HDR}"
        COMMAND "${WAYLAND_SCANNER}" client-header "${XML_PATH}" "${HDR}"
        DEPENDS "${XML_PATH}"
        COMMENT "Generating Wayland client header for ${XML_NAME}"
    )
    add_custom_command(
        OUTPUT "${SRC}"
        COMMAND "${WAYLAND_SCANNER}" private-code "${XML_PATH}" "${SRC}"
        DEPENDS "${XML_PATH}" "${HDR}"
        COMMENT "Generating Wayland protocol code for ${XML_NAME}"
    )
    set(${OUT_SRCS} ${${OUT_SRCS}} "${HDR}" "${SRC}" PARENT_SCOPE)
endfunction()

set(WL_PROTOCOL_SRCS)
dms_add_wl_protocol(WL_PROTOCOL_SRCS "wlr-output-management-unstable-v1.xml" "wlr-output-management-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "wlr-output-power-management-unstable-v1.xml" "wlr-output-power-management-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "wlr-gamma-control-unstable-v1.xml" "wlr-gamma-control-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "ext-data-control-v1.xml" "ext-data-control-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "wlr-screencopy-unstable-v1.xml" "wlr-screencopy-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "xdg-shell.xml" "xdg-shell")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "wlr-layer-shell-unstable-v1.xml" "wlr-layer-shell-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "xdg-output-unstable-v1.xml" "xdg-output-unstable-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "cursor-shape-v1.xml" "cursor-shape-v1")
dms_add_wl_protocol(WL_PROTOCOL_SRCS "viewporter.xml" "viewporter")

add_library(dms_backend_lib STATIC
    ${WL_PROTOCOL_SRCS}
    src/ipc/ipc_router.cpp
    src/ipc/ipc_server.cpp
    src/dgop/dgop_json.cpp
    src/dgop/low_prio_worker.cpp
    src/dgop/net_diag.cpp
    src/dgop/proc_helpers.cpp
    src/dgop/proc_sampler.cpp
    src/dgop/process_collector.cpp
    src/dgop/sysmon_helper.cpp
    src/dgop/system_monitors.cpp
    src/brightness/sysfs_backend.cpp
    src/brightness/logind_backend.cpp
    src/brightness/brightness_manager.cpp
    src/evdev/evdev_manager.cpp
    src/rfkill/rfkill_manager.cpp
    src/globalshortcuts/globalshortcuts_manager.cpp
    src/globalshortcuts/hyprland_shortcuts.cpp
    src/loginctl/login1_client.hpp
    src/loginctl/login1_dbus_client.cpp
    src/loginctl/loginctl_manager.cpp
    src/freedesktop/freedesktop_manager.cpp
    src/mime/mime_manager.cpp
    src/drives/drives_manager.cpp
    src/wayland/wl_shared_context.cpp
    src/wayland/gamma_manager.cpp
    src/wayland/output_power.cpp
    src/wlroutput/wlroutput_manager.cpp
    src/clipboard/clipboard_manager.cpp
    src/clipboard/clipboard_writer.cpp
    src/bluez/bluez_manager.cpp
    src/bluez/sony_mdr.cpp
    src/network/network_manager.cpp
    src/network/network_ext.cpp
    src/apppicker/apppicker_manager.cpp
    src/notifyactions/notifyactions_manager.cpp
    src/fcitx5/fcitx5_manager.cpp
    src/wellbeing/wellbeing_manager.cpp
    src/thememode/thememode_manager.cpp
    src/wallpaper/wallpaper_glow.cpp
    src/wallpaper/wallpaper_manager.cpp
    src/depthscape/depthscape_manager.cpp
    src/location/location_manager.cpp
    src/tailscale/tailscale_manager.cpp
    src/weather/weather_manager.cpp
    src/matugen/matugen_color.cpp
    src/matugen/material_scheme.cpp
    src/matugen/matugen_manager.cpp
    src/matugen/browser_themes.cpp
    src/dbus/dbus_manager.cpp
    src/files/files_manager.cpp
    src/firewall/firewall_manager.cpp
    src/firewall/firewall_rules.cpp
    src/firewall/firewalld_backend.cpp
    src/firewall/ufw_backend.cpp
    src/plugins/registry_manager.cpp
    src/cups/cups_manager.cpp
    src/lyrics/lyrics_manager.hpp
    src/lyrics/lyrics_manager.cpp
    src/sysupdate/sysupdate_manager.hpp
    src/sysupdate/sysupdate_manager.cpp
    src/trayrecovery/trayrecovery_manager.hpp
    src/trayrecovery/trayrecovery_manager.cpp
    src/launcher/qtbase_runner.cpp
    src/screenshot/screenshot_image.cpp
    src/screenshot/screenshot_state.cpp
    src/screenshot/screenshot_wayland.cpp
    src/screenshot/screenshot_runner.cpp
    src/cli/cli_commands.cpp
    src/cli/autostart_commands.cpp
    src/cli/config_commands.cpp
    src/cli/profile_commands.cpp
    src/iconfolders/iconfolders.cpp
    src/install/installer.cpp
    src/server/backend_runtime.cpp
)

target_include_directories(dms_backend_lib
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${WL_PROTO_OUT_DIR}
)

target_link_libraries(dms_backend_lib
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::DBus
        PkgConfig::YYJSON
        PkgConfig::LIBEVDEV
        PkgConfig::LIBUDEV
        PkgConfig::SYSTEMD
        PkgConfig::WAYLAND_CLIENT
        PkgConfig::XKBCOMMON
        PkgConfig::SQLITE3
        PkgConfig::CUPS
        PkgConfig::QRENCODE
        PkgConfig::LIBPNG
        PkgConfig::LIBJPEG
)

target_compile_options(dms_backend_lib
    PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic>
)

if(DMS_ENABLE_ASAN)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_executable(dms
    src/main.cpp
)

target_link_libraries(dms
    PRIVATE
        dms_backend_lib
)

target_compile_options(dms
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(duxinstall
    src/duxinstall_main.cpp
)

target_link_libraries(duxinstall
    PRIVATE
        dms_backend_lib
)

target_compile_options(duxinstall
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

if(DMS_BUILD_TESTS OR DMS_BUILD_BENCH)
    enable_testing()
    add_subdirectory(tests)
endif()
