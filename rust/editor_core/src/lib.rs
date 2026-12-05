//! Editor logic that sits behind the Qt user interface.
//!
//! The C++ side owns the widgets and calls into this crate through the cxx
//! bridge below.

#[cxx::bridge(namespace = "editor_core")]
mod ffi {
    extern "Rust" {
        /// Text for the status bar that shows the Rust core is linked in and
        /// received `lexer_count` from the C++ side.
        fn core_banner(lexer_count: i32) -> String;
    }
}

fn core_banner(lexer_count: i32) -> String {
    format!(
        "Rust core {} ({}-{}) | Lexilla: {} lexers",
        env!("CARGO_PKG_VERSION"),
        std::env::consts::ARCH,
        std::env::consts::OS,
        lexer_count
    )
}

#[cfg(test)]
mod tests {
    use super::core_banner;

    #[test]
    fn banner_reports_version_and_lexer_count() {
        let banner = core_banner(42);
        assert!(banner.starts_with("Rust core 0.1.0 ("));
        assert!(banner.ends_with("| Lexilla: 42 lexers"));
    }
}
