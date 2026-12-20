cmake_minimum_required(VERSION 3.21)
project(DmsSpineVisualCheck LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui GuiPrivate Qml Quick)

add_executable(render_visual render_visual.cpp)
target_compile_definitions(render_visual PRIVATE SOURCE_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/visual_check.qml")
target_link_libraries(render_visual PRIVATE Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::Qml Qt6::Quick)
