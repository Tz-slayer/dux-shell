cmake_minimum_required(VERSION 3.21)
project(DmsDepthSpatial3D LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick3D Concurrent)

add_library(depthscape_spatial3d MODULE
    depthmeshgeometry.cpp
    depthmeshgeometry.h
    plugin.cpp
)
target_link_libraries(depthscape_spatial3d PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick3D Qt6::Concurrent)
# The QML module is imported by relative path, so the plugin has to sit next to
# its qmldir in the source tree.
set_target_properties(depthscape_spatial3d PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
