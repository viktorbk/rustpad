fn main() {
    // Qt for WebAssembly is built without C++ exceptions, so the bridge is too.
    cxx_build::bridge("src/lib.rs")
        .std("c++17")
        .define("RUST_CXX_NO_EXCEPTIONS", None)
        .compile("editor_core_bridge");

    println!("cargo:rerun-if-changed=src/lib.rs");
}
