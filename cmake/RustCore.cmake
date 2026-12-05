# Builds the Rust core (rust/editor_core) as a static library with cargo and
# exposes it as the imported target `editor_core`. The C++ side talks to it
# through the header that the cxx bridge generates.

find_program(CARGO_EXECUTABLE cargo REQUIRED)

if(EMSCRIPTEN)
    set(rust_target wasm32-unknown-emscripten)
else()
    message(FATAL_ERROR "Only the Emscripten (WebAssembly) build is set up so far")
endif()

set(rust_crate_dir "${CMAKE_SOURCE_DIR}/rust/editor_core")
set(rust_target_dir "${CMAKE_BINARY_DIR}/rust")
set(rust_library "${rust_target_dir}/${rust_target}/release/libeditor_core.a")
set(rust_bridge_include_dir "${rust_target_dir}/cxxbridge")
file(MAKE_DIRECTORY "${rust_bridge_include_dir}")

string(REPLACE "-" "_" rust_target_env "${rust_target}")

# The Rust core is always built optimized, whatever the build type of the app:
# it is small, an unoptimized core would only slow the editor down, and its
# debug assertions are exercised by `cargo test`.
#
# cargo tracks its own inputs, so it runs on every build and is a no-op when
# nothing changed. The compiler and archiver are handed over explicitly so the
# bridge's C++ glue is built with the same Emscripten as the rest of the app.
add_custom_target(editor_core_cargo ALL
    COMMAND ${CMAKE_COMMAND} -E env
        "CXX_${rust_target_env}=${CMAKE_CXX_COMPILER}"
        "AR_${rust_target_env}=${CMAKE_AR}"
        "CXXFLAGS_${rust_target_env}=-DRUST_CXX_NO_EXCEPTIONS"
        "CARGO_TARGET_DIR=${rust_target_dir}"
        ${CARGO_EXECUTABLE} build --release
            --target ${rust_target}
            --manifest-path "${rust_crate_dir}/Cargo.toml"
    BYPRODUCTS "${rust_library}" "${rust_bridge_include_dir}/editor_core/src/lib.rs.h"
    WORKING_DIRECTORY "${rust_crate_dir}"
    COMMENT "Building Rust core (cargo, ${rust_target})"
    USES_TERMINAL
    VERBATIM
)

add_library(editor_core STATIC IMPORTED GLOBAL)
set_target_properties(editor_core PROPERTIES IMPORTED_LOCATION "${rust_library}")
target_include_directories(editor_core INTERFACE "${rust_bridge_include_dir}")
add_dependencies(editor_core editor_core_cargo)
