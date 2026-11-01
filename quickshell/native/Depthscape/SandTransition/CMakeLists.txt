cmake_minimum_required(VERSION 3.21)
project(DmsDepthSandTransition LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick QuickPrivate)

add_library(depthscape_sandtransition MODULE
    sandmesh.cpp
    sandmesh.h
    plugin.cpp
)
target_link_libraries(depthscape_sandtransition PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickPrivate)

set_target_properties(depthscape_sandtransition PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
