//! Editor logic that sits behind the Qt user interface.
//!
//! The C++ side owns the widgets and calls into this crate through the cxx
//! bridge below.

mod commands;
mod documents;
mod menu_data;
mod status_bar;

use commands::{menu_entries, toolbar_entries};
use documents::{tabs_to_close, untitled_name};
use status_bar::{status_bar_panel_widths, status_bar_texts};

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

    #[derive(Debug, PartialEq, Eq)]
    enum MenuEntryKind {
        Submenu,
        Command,
        Separator,
    }

    /// One row of the menu tree, listed depth-first: a submenu header is
    /// followed by its children, which are one level deeper.
    struct MenuEntry {
        depth: u8,
        kind: MenuEntryKind,
        /// Command id as in Notepad++; 0 for submenus and separators.
        id: u32,
        /// Text with `&` marking the access key.
        label: String,
        /// Shortcut as shown in the menu, or empty.
        shortcut: String,
        /// The same shortcut in the form Qt parses; empty when the menu must
        /// not bind the key itself.
        key_sequence: String,
    }

    /// One toolbar button, left to right; id 0 is a separator.
    struct ToolbarEntry {
        id: u32,
        /// Icon file name without extension.
        icon: String,
        tooltip: String,
    }

    /// Which documents a "close several" command closes.
    enum CloseScope {
        All,
        AllButActive,
        ToLeft,
        ToRight,
        Unchanged,
    }

    struct UntitledName {
        number: u32,
        title: String,
    }

    extern "Rust" {
        /// Builds the status bar texts the way Notepad++ shows them.
        /// `selections` holds every selection range, in any order.
        fn status_bar_texts(status: &EditorStatus, selections: &[SelectionRange]) -> StatusBarTexts;

        /// Widths of the status bar panels for a bar `available` pixels wide:
        /// the document type panel, one entry per panel in `preferred`, then
        /// the empty strip at the end. `content` is what each text needs.
        fn status_bar_panel_widths(available: u32, preferred: &[u32], content: &[u32], tail: u32) -> Vec<u32>;

        fn menu_entries() -> Vec<MenuEntry>;
        fn toolbar_entries() -> Vec<ToolbarEntry>;

        /// Name for a new document, given the numbers of the open "new N" documents.
        fn untitled_name(used_numbers: &[u32]) -> UntitledName;

        /// Tab indexes to close, highest first. `modified` has one flag per tab.
        fn tabs_to_close(scope: CloseScope, active: usize, modified: &[bool]) -> Vec<usize>;
    }
}
