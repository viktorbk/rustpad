//! Editor logic that sits behind the Qt user interface.
//!
//! The C++ side owns the widgets and calls into this crate through the cxx
//! bridge below.

mod status_bar;

use status_bar::status_bar_texts;

#[cxx::bridge(namespace = "editor_core")]
mod ffi {
    /// Line-ending convention of the document.
    enum EolMode {
        Windows,
        Macintosh,
        Unix,
    }

    /// One selection range as reported by the editing component.
    struct SelectionRange {
        /// Characters (not bytes) between the start and the end of the range.
        char_count: usize,
        /// Zero-based line that holds the start of the range.
        first_line: usize,
        /// Zero-based line that holds the end of the range.
        last_line: usize,
        /// Whether the range ends exactly at the start of `last_line`.
        ends_at_line_start: bool,
    }

    /// What the status bar needs to know about the document and the caret.
    struct EditorStatus {
        /// Document length in bytes.
        length: usize,
        line_count: usize,
        /// Zero-based byte position of the caret.
        caret_position: usize,
        /// Zero-based line of the caret.
        caret_line: usize,
        /// Zero-based column of the caret, with tabs expanded.
        caret_column: usize,
        /// Whether the selection is a rectangular (column) selection.
        rectangular_selection: bool,
        eol_mode: EolMode,
        overtype: bool,
    }

    /// The text of each status bar panel, left to right.
    struct StatusBarTexts {
        document_type: String,
        document_size: String,
        position: String,
        eol_format: String,
        encoding: String,
        typing_mode: String,
    }

    extern "Rust" {
        /// Builds the status bar texts the way Notepad++ shows them.
        /// `selections` holds every selection range, in any order.
        fn status_bar_texts(status: &EditorStatus, selections: &[SelectionRange]) -> StatusBarTexts;
    }
}
