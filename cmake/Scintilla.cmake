# Scintilla (editing component) and Lexilla (lexers), pinned to the versions
# shipped with Notepad++ 8.9.9. Neither project has a CMake build, so the
# targets are defined here from the upstream source lists.

include(FetchContent)

FetchContent_Declare(scintilla
    URL https://www.scintilla.org/scintilla569.zip
    URL_HASH SHA256=fddc637afa6e3a9205a5ad67c777d711a921ed2797d792f3034010c1be1539d6
)
FetchContent_Declare(lexilla
    URL https://www.scintilla.org/lexilla555.zip
    URL_HASH SHA256=713ada097b7da0594638e2c5723d8dea486653c23ec2e0c12631df7e5b7f0991
)
FetchContent_MakeAvailable(scintilla lexilla)

# --- Scintilla core + its Qt platform layer (ScintillaEditBase widget) -------

file(GLOB scintilla_core_sources CONFIGURE_DEPENDS "${scintilla_SOURCE_DIR}/src/*.cxx")
set(scintilla_qt_dir "${scintilla_SOURCE_DIR}/qt/ScintillaEditBase")

qt_add_library(scintilla_qt STATIC
    ${scintilla_core_sources}
    "${scintilla_qt_dir}/PlatQt.cpp"
    "${scintilla_qt_dir}/PlatQt.h"
    "${scintilla_qt_dir}/ScintillaQt.cpp"
    "${scintilla_qt_dir}/ScintillaQt.h"
    "${scintilla_qt_dir}/ScintillaEditBase.cpp"
    "${scintilla_qt_dir}/ScintillaEditBase.h"
)
set_target_properties(scintilla_qt PROPERTIES AUTOMOC ON)
# src/ is public because ScintillaEditBase.h includes headers from it.
target_include_directories(scintilla_qt
    PUBLIC "${scintilla_SOURCE_DIR}/include" "${scintilla_SOURCE_DIR}/src" "${scintilla_qt_dir}"
)
# EXPORT_IMPORT_API is emptied because the widget is linked statically.
target_compile_definitions(scintilla_qt PUBLIC SCINTILLA_QT=1 EXPORT_IMPORT_API=)
if(EMSCRIPTEN)
    # On wasm32, ptrdiff_t is `long`: the same size as `int` but a distinct type.
    # Scintilla's own switch for that case makes RunStyles.cxx instantiate the
    # ptrdiff_t-based templates that would otherwise be missing at link time.
    target_compile_definitions(scintilla_qt PRIVATE PTRDIFF_DOESNT_ALIAS_INT)
endif()
target_compile_options(scintilla_qt PRIVATE -w)
target_link_libraries(scintilla_qt PUBLIC Qt6::Widgets Qt6::Core5Compat)

# --- Lexilla ------------------------------------------------------------------

file(GLOB lexilla_sources CONFIGURE_DEPENDS
    "${lexilla_SOURCE_DIR}/src/Lexilla.cxx"
    "${lexilla_SOURCE_DIR}/lexlib/*.cxx"
    "${lexilla_SOURCE_DIR}/lexers/*.cxx"
)

add_library(lexilla STATIC ${lexilla_sources})
target_include_directories(lexilla
    PUBLIC "${lexilla_SOURCE_DIR}/include" "${scintilla_SOURCE_DIR}/include"
    PRIVATE "${lexilla_SOURCE_DIR}/lexlib"
)
target_compile_options(lexilla PRIVATE -w)
