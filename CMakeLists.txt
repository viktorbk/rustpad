cmake_minimum_required(VERSION 3.24)

project(editor VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Off by default so that a plain build never ships them; tools/build-wasm.ps1
# turns them on for development builds, which the end-to-end tests need.
option(EDITOR_TEST_HOOKS "Expose editor state to page JavaScript for the end-to-end tests" OFF)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Core5Compat)
qt_standard_project_setup()
set(CMAKE_AUTORCC ON)

include(cmake/Scintilla.cmake)
include(cmake/RustCore.cmake)

qt_add_executable(editor
    src/main.cpp
    src/Commands.cpp
    src/Commands.h
    src/DocumentManager.cpp
    src/DocumentManager.h
    src/DocumentTabBar.cpp
    src/DialogFocus.h
    src/DocumentTabBar.h
    src/EditCommands.cpp
    src/EditCommands.h
    src/EditorStatus.cpp
    src/EditorStatus.h
    src/EditorStatusBar.cpp
    src/EditorStatusBar.h
    src/EditorWidget.cpp
    src/EditorWidget.h
    src/FileController.cpp
    src/FileController.h
    src/Languages.cpp
    src/Languages.h
    src/MacroController.cpp
    src/MacroController.h
    src/MainWindow.cpp
    src/MainWindow.h
    src/ShortcutDialog.cpp
    src/ShortcutDialog.h
    src/generated/CommandIds.h
    resources/fonts.qrc
    resources/icons.qrc
)

if(EMSCRIPTEN)
    target_sources(editor PRIVATE src/WasmBrowser.cpp src/WasmBrowser.h src/WasmFiles.cpp src/WasmFiles.h)
endif()

if(EDITOR_TEST_HOOKS AND EMSCRIPTEN)
    target_sources(editor PRIVATE src/TestHooks.cpp src/TestHooks.h)
    target_compile_definitions(editor PRIVATE EDITOR_TEST_HOOKS)
endif()

target_include_directories(editor PRIVATE src)

target_link_libraries(editor PRIVATE
    Qt6::Widgets
    scintilla_qt
    lexilla
    editor_core
)
