cmake_minimum_required(VERSION 3.21)
project(DuxSpine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick)

set(SPINE_RUNTIME_42_DIR "" CACHE PATH "Official Spine 4.2 runtime checkout")
set(SPINE_RUNTIME_43_DIR "" CACHE PATH "Official Spine 4.3 runtime checkout")

if(NOT SPINE_RUNTIME_42_DIR AND DEFINED ENV{SPINE_RUNTIME_42_DIR})
    set(SPINE_RUNTIME_42_DIR "$ENV{SPINE_RUNTIME_42_DIR}")
endif()
if(NOT SPINE_RUNTIME_43_DIR AND DEFINED ENV{SPINE_RUNTIME_43_DIR})
    set(SPINE_RUNTIME_43_DIR "$ENV{SPINE_RUNTIME_43_DIR}")
endif()
if(NOT SPINE_RUNTIME_42_DIR AND EXISTS "$ENV{HOME}/.cache/dms-spine/runtimes-4.2/spine-cpp/spine-cpp/include/spine/spine.h")
    set(SPINE_RUNTIME_42_DIR "$ENV{HOME}/.cache/dms-spine/runtimes-4.2")
endif()
if(NOT SPINE_RUNTIME_43_DIR AND EXISTS "$ENV{HOME}/.cache/dms-spine/runtimes-4.3/spine-cpp/include/spine/spine.h")
    set(SPINE_RUNTIME_43_DIR "$ENV{HOME}/.cache/dms-spine/runtimes-4.3")
endif()

find_program(QSB_EXECUTABLE NAMES qsb qsb-qt6 HINTS /usr/lib/qt6/bin REQUIRED)

set(QSB_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/qsb")
file(MAKE_DIRECTORY "${QSB_OUT_DIR}")

function(dux_compile_qsb OUT_VAR SRC DEST_NAME EXTRA_ARGS)
    set(OUT_PATH "${QSB_OUT_DIR}/${DEST_NAME}")
    add_custom_command(
        OUTPUT "${OUT_PATH}"
        COMMAND "${QSB_EXECUTABLE}" ${EXTRA_ARGS} -o "${OUT_PATH}" "${SRC}"
        DEPENDS "${SRC}"
        COMMENT "Compiling shader ${DEST_NAME}"
    )
    set(${OUT_VAR} "${OUT_PATH}" PARENT_SCOPE)
endfunction()

dux_compile_qsb(SPINE_VERT_QSB "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spine.vert" "spine.vert.qsb" "--glsl;100es,120,150;--hlsl;50;--msl;12")
dux_compile_qsb(SPINE_FRAG_QSB "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spine.frag" "spine.frag.qsb" "--glsl;100es,120,150;--hlsl;50;--msl;12")

set(GENERATED_QRC "${CMAKE_CURRENT_BINARY_DIR}/spine_shaders.qrc")
file(WRITE "${GENERATED_QRC}"
"<RCC>\n  <qresource prefix=\"/dux/spine/shaders\">\n    <file alias=\"spine.vert.qsb\">${SPINE_VERT_QSB}</file>\n    <file alias=\"spine.frag.qsb\">${SPINE_FRAG_QSB}</file>\n  </qresource>\n</RCC>\n")
set_source_files_properties("${SPINE_VERT_QSB}" "${SPINE_FRAG_QSB}" PROPERTIES GENERATED TRUE)
qt6_add_resources(SPINE_QRC_SRCS "${GENERATED_QRC}")

add_library(dux_spine MODULE
    plugin.cpp
    spine_material.cpp
    spine_material.h
    spine_runtime.cpp
    spine_runtime.h
    spine_scene_view.cpp
    spine_scene_view.h
    spine_abi.h
    ${SPINE_QRC_SRCS}
)
target_link_libraries(dux_spine PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick ${CMAKE_DL_LIBS})
set_target_properties(dux_spine PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

function(add_spine_runtime_adapter TARGET_NAME RUNTIME_DIR IS_43)
    if(IS_43)
        set(SPINE_CPP "${RUNTIME_DIR}/spine-cpp")
    else()
        set(SPINE_CPP "${RUNTIME_DIR}/spine-cpp/spine-cpp")
    endif()
    if(NOT EXISTS "${SPINE_CPP}/include/spine/spine.h")
        message(FATAL_ERROR "Invalid SPINE_RUNTIME dir for ${TARGET_NAME}: ${RUNTIME_DIR}")
    endif()
    file(GLOB SPINE_SOURCES CONFIGURE_DEPENDS "${SPINE_CPP}/src/spine/*.cpp")
    add_library(${TARGET_NAME} SHARED
        spine_rt_adapter.cpp
        ${SPINE_SOURCES}
    )
    target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${SPINE_CPP}/include")
    target_compile_definitions(${TARGET_NAME} PRIVATE SPINE_RT_43=${IS_43})
    target_compile_options(${TARGET_NAME} PRIVATE -fvisibility=hidden)
    set_target_properties(${TARGET_NAME} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
endfunction()

if(SPINE_RUNTIME_42_DIR)
    add_spine_runtime_adapter(dux_spine_rt42 "${SPINE_RUNTIME_42_DIR}" 0)
endif()
if(SPINE_RUNTIME_43_DIR)
    add_spine_runtime_adapter(dux_spine_rt43 "${SPINE_RUNTIME_43_DIR}" 1)
endif()

enable_testing()
if(SPINE_RUNTIME_42_DIR AND SPINE_RUNTIME_43_DIR)
    add_executable(test_spine_runtime
        tests/test_spine_runtime.cpp
        spine_runtime.cpp
        spine_runtime.h
        spine_abi.h
    )
    target_include_directories(test_spine_runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_spine_runtime PRIVATE Qt6::Core Qt6::Gui ${CMAKE_DL_LIBS})
    target_compile_definitions(test_spine_runtime PRIVATE
        DUX_SPINE_PLUGIN_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_dependencies(test_spine_runtime dux_spine_rt42 dux_spine_rt43)
    add_test(NAME spine_runtime_dual_version COMMAND test_spine_runtime)
endif()
