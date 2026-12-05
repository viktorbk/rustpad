cmake_minimum_required(VERSION 3.24)

project(editor VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Core5Compat)
qt_standard_project_setup()

include(cmake/Scintilla.cmake)
include(cmake/RustCore.cmake)

qt_add_executable(editor
    src/main.cpp
    src/MainWindow.cpp
    src/MainWindow.h
)

target_link_libraries(editor PRIVATE
    Qt6::Widgets
    scintilla_qt
    lexilla
    editor_core
)
