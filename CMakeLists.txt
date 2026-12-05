cmake_minimum_required(VERSION 3.24)

project(editor VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(EDITOR_TEST_HOOKS "Expose editor state to page JavaScript for the end-to-end tests" ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Core5Compat)
qt_standard_project_setup()

include(cmake/Scintilla.cmake)
include(cmake/RustCore.cmake)

qt_add_executable(editor
    src/main.cpp
    src/EditorStatus.cpp
    src/EditorStatus.h
    src/EditorStatusBar.cpp
    src/EditorStatusBar.h
    src/EditorWidget.cpp
    src/EditorWidget.h
    src/MainWindow.cpp
    src/MainWindow.h
)

if(EMSCRIPTEN)
    target_sources(editor PRIVATE src/WasmBrowser.cpp src/WasmBrowser.h)
endif()

if(EDITOR_TEST_HOOKS AND EMSCRIPTEN)
    target_sources(editor PRIVATE src/TestHooks.cpp src/TestHooks.h)
    target_compile_definitions(editor PRIVATE EDITOR_TEST_HOOKS)
endif()

target_link_libraries(editor PRIVATE
    Qt6::Widgets
    scintilla_qt
    lexilla
    editor_core
)
