find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
find_package(GTest REQUIRED)

if(DMS_BUILD_TESTS)
    add_executable(dms_cpp_tests
        test_main.cpp
        test_json_ipc.cpp
        test_brightness.cpp
        test_evdev.cpp
        test_dgop.cpp
        test_loginctl.cpp
        test_freedesktop.cpp
        test_mime_drives.cpp
        test_wayland_clipboard.cpp
        test_bluez_network.cpp
        test_services_batch3.cpp
        test_services_batch4.cpp
        test_services_batch5.cpp
        test_services_batch6.cpp
        test_depthscape.cpp
        test_wallpaper_glow.cpp
        test_cli.cpp
        test_hyprland_shortcuts.cpp
        test_firewall.cpp
    )

    target_link_libraries(dms_cpp_tests
        PRIVATE
            dms_backend_lib
            Qt6::Test
            GTest::gtest
    )

    target_compile_options(dms_cpp_tests
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )

    include(GoogleTest)
    gtest_discover_tests(dms_cpp_tests)
endif()

if(DMS_BUILD_BENCH)
    add_executable(dms_cpp_bench
        bench_ipc.cpp
    )

    target_link_libraries(dms_cpp_bench
        PRIVATE
            dms_backend_lib
    )

    target_compile_options(dms_cpp_bench
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )
endif()
