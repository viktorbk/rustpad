//! Editor logic that sits behind the Qt user interface.
//!
//! The C++ side owns the widgets and calls into this crate through the cxx
//! bridge below.

mod commands;
mod detect;
mod documents;
mod files;
mod language_data;
mod languages;
mod macro_data;
mod macros;
mod menu_data;
mod saved_macros;
mod status_bar;
mod text_ops;
mod welcome;

use commands::{menu_entries, toolbar_entries};
use detect::{detect_language, language_from_first_line};
use documents::{default_eol_mode, tabs_to_close, untitled_name};
use files::{decode_file, encode_file};
use languages::{language_commands, language_comments, language_description, language_for_file, language_setup};
use macros::{
    macro_command_states, macro_message_carries_text, macro_pasted_text, macro_record_command, macro_record_message,
    run_until_eof_again, run_until_eof_start,
};
use saved_macros::{
    default_saved_macros, saved_macro, saved_macros_from_text, saved_macros_remove, saved_macros_to_text, shortcut_keys,
    shortcut_problem, shortcut_text,
};
use status_bar::{selection_lines_matter, status_bar_panel_widths, status_bar_texts};
use text_ops::{
    comment_lines, convert_case, convert_tabs, format_date_time, remove_consecutive_duplicate_lines, remove_duplicate_lines,
    remove_empty_lines, sort_lines, trim_lines,
};
use welcome::welcome_text;

/// The app's name, as shown in the page title, the ? menu and the About dialog.
pub const APP_NAME: &str = "RustPad++";

fn app_name() -> String {
    APP_NAME.to_owned()
}

/// The crate's version is the app's: `tools/publish.ps1` raises it for every
/// published build.
fn app_version() -> String {
    env!("CARGO_PKG_VERSION").to_owned()
}

#[cxx::bridge(namespace = "editor_core")]
mod ffi {
    /// Line-ending convention of the document.
    #[derive(Debug, PartialEq, Eq)]
    enum EolMode {
        Windows,
        Macintosh,
        Unix,
    }

    /// Character encoding of a document's file.
    #[derive(Debug, PartialEq, Eq)]
    enum FileEncoding {
        Utf8,
        Utf8Bom,
        Utf16BeBom,
        Utf16LeBom,
        /// Windows-1252.
        Ansi,
    }

    /// A file's content as the editor holds it.
    struct DecodedFile {
        /// The text as UTF-8, without a byte order mark.
        text: Vec<u8>,
        encoding: FileEncoding,
        /// Kind of the first line ending; meaningless without one.
        eol: EolMode,
        has_line_ending: bool,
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
        encoding: FileEncoding,
        /// The document's language: the Language menu command that selects it.
        language: u32,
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

    /// The choices of Edit > Convert Case to.
    #[derive(Debug, PartialEq, Eq)]
    enum TextCase {
        Upper,
        Lower,
        /// Every word capitalised and the rest made small.
        ProperForce,
        /// Every word capitalised, capitals elsewhere left alone.
        ProperBlend,
        SentenceForce,
        SentenceBlend,
        Invert,
        Random,
    }

    /// The orders of Edit > Line Operations > Sort Lines ...
    #[derive(Debug, PartialEq, Eq)]
    enum LineSort {
        Lexicographic,
        LexicographicIgnoringCase,
        Integer,
        DecimalComma,
        DecimalDot,
        Length,
        Reverse,
        Random,
    }

    /// What a line operation made of the text it was given.
    struct LinesResult {
        text: Vec<u8>,
        changed: bool,
        /// A sort by number met a line that is no number: its index among the
        /// lines given, otherwise -1. The text is then as it was.
        failed_line: i64,
    }

    /// The choices of Edit > Blank Operations that turn tabs into spaces or back.
    #[derive(Debug, PartialEq, Eq)]
    enum TabConversion {
        TabsToSpaces,
        /// Only in the white space a line starts with.
        SpacesToTabsLeading,
        SpacesToTabsAll,
    }

    struct TabsResult {
        text: Vec<u8>,
        changed: bool,
        /// Where the caret is in its line afterwards, as a byte offset.
        caret_offset: usize,
    }

    /// What Edit > Comment/Uncomment does to each line.
    #[derive(Debug, PartialEq, Eq)]
    enum CommentMode {
        Toggle,
        Comment,
        Uncomment,
    }

    /// The comment symbols of a language and its rules for them.
    struct CommentSymbols {
        /// Starts a comment that runs to the end of the line; empty if the
        /// language has none.
        line: String,
        /// Start and end of a comment that can stop anywhere; empty if the
        /// language has none.
        start: String,
        end: String,
        /// A space follows the line symbol when a line is commented.
        space_after_line_symbol: bool,
        /// The line symbol goes in the first column instead of after the indent.
        at_line_start: bool,
        /// Empty lines are commented too.
        empty_lines_too: bool,
    }

    struct CommentResult {
        text: Vec<u8>,
        changed: bool,
        /// Where the selection is afterwards, as offsets into the text.
        selection_start: usize,
        selection_end: usize,
        /// How many lines had a comment removed.
        uncommented: u32,
    }

    /// What a step of a macro replays.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    enum MacroStepKind {
        /// An editor message whose parameters are numbers.
        Message,
        /// An editor message whose last parameter is `text`.
        TextMessage,
        /// A menu command; `message` is its id.
        Command,
        /// Text pasted from outside the macro: `text`, with line feeds.
        PastedText,
    }

    /// One step of a recorded macro.
    #[derive(Clone)]
    struct MacroStep {
        kind: MacroStepKind,
        message: u32,
        wparam: usize,
        lparam: isize,
        text: Vec<u8>,
    }

    /// Which commands of the Macro menu are available.
    struct MacroCommandStates {
        start: bool,
        stop: bool,
        playback: bool,
        save: bool,
        run_multiple: bool,
    }

    /// A macro kept under a name. Its shortcut is held as Notepad++ holds
    /// it: Ctrl, Alt, Shift and a Windows key code, 0 for no shortcut.
    struct SavedMacro {
        name: String,
        ctrl: bool,
        alt: bool,
        shift: bool,
        key: u32,
        steps: Vec<MacroStep>,
    }

    /// A key a shortcut can use: its Windows key code and its name.
    struct ShortcutKey {
        code: u32,
        name: String,
    }

    /// Why a key combination cannot be a shortcut in a browser.
    #[derive(Debug, PartialEq, Eq)]
    enum ShortcutProblem {
        None,
        UnknownKey,
        /// A key for typing or moving about, without Ctrl or Alt.
        NeedsCtrlOrAlt,
        /// The browser keeps it for its own tabs and windows.
        KeptByBrowser,
    }

    /// Where "run until the end of file" stands; see `run_until_eof_again`.
    struct RunUntilEof {
        last_line: i64,
        current_line: i64,
        runs: u32,
        cursor_moved_up: bool,
        delta_last_line: i64,
        delta_current_line: i64,
    }

    /// Words for one of a lexer's keyword lists.
    struct KeywordList {
        index: u8,
        /// Separated by single spaces.
        words: String,
    }

    struct LexerProperty {
        name: String,
        value: String,
    }

    /// How one kind of text (keyword, comment, ...) is drawn.
    struct TextStyle {
        /// The lexer's number for this kind of text.
        id: u8,
        /// Colours as the editing component takes them: 0xBBGGRR. A colour
        /// that is not set stays the default one.
        has_foreground: bool,
        foreground: u32,
        has_background: bool,
        background: u32,
        bold: bool,
        italic: bool,
        underline: bool,
        /// The background colour runs on to the window edge after a line's end.
        eol_filled: bool,
        /// Text of this kind is not shown.
        hidden: bool,
    }

    /// What the editing component needs to highlight a language.
    struct LanguageSetup {
        /// Name of the Lexilla lexer; empty for normal text.
        lexer: String,
        keywords: Vec<KeywordList>,
        properties: Vec<LexerProperty>,
        /// The characters that make up a word in this language, or empty for
        /// the usual ones.
        word_chars: String,
        styles: Vec<TextStyle>,
    }

    extern "Rust" {
        /// The app's name, as shown in the page title and the About dialog.
        fn app_name() -> String;

        /// The app's version ("0.0.1"), as shown in the ? menu and the About dialog.
        fn app_version() -> String;

        /// The text the first document of a visit holds: what the app is and
        /// how to use it, with the given line endings.
        fn welcome_text(eol: EolMode) -> String;

        /// Builds the status bar texts the way Notepad++ shows them.
        /// `selections` holds every selection range, in any order.
        fn status_bar_texts(status: &EditorStatus, selections: &[SelectionRange]) -> StatusBarTexts;

        /// Whether `status_bar_texts` uses the line fields of the selection
        /// ranges for this many selections; if not they can be left at zero.
        fn selection_lines_matter(selection_count: usize, rectangular_selection: bool) -> bool;

        /// Widths of the status bar panels for a bar `available` pixels wide:
        /// the document type panel, one entry per panel in `preferred`, then
        /// the empty strip at the end. `content` is what each text needs.
        fn status_bar_panel_widths(available: u32, preferred: &[u32], content: &[u32], tail: u32) -> Vec<u32>;

        fn menu_entries() -> Vec<MenuEntry>;
        fn toolbar_entries() -> Vec<ToolbarEntry>;

        /// Name for a new document, given the numbers of the open "new N" documents.
        fn untitled_name(used_numbers: &[u32]) -> UntitledName;

        /// Line endings for a new document, given the name of the system the
        /// app runs on: Windows (CR LF) on Windows, otherwise Unix (LF).
        fn default_eol_mode(platform: &str) -> EolMode;

        /// Tab indexes to close, highest first. `modified` has one flag per tab.
        fn tabs_to_close(scope: CloseScope, active: usize, modified: &[bool]) -> Vec<usize>;

        /// The Language menu commands that work: "None (Normal Text)" first,
        /// then one per language with syntax highlighting. A document's
        /// language is identified by its command.
        fn language_commands() -> Vec<u32>;

        /// The language a file name stands for, going by its extension; the
        /// normal text command when the name says nothing.
        fn language_for_file(name: &str) -> u32;

        /// What the status bar calls a document in this language.
        fn language_description(command: u32) -> String;

        fn language_setup(command: u32) -> LanguageSetup;

        /// Guesses the language of text that has no file name, such as text
        /// pasted into a new document: a language command, or the normal text
        /// command unless the signs are clear. `text` is UTF-8.
        fn detect_language(text: &[u8]) -> u32;

        /// Notepad++'s rules for a file whose name does not tell its
        /// language: a `#!` line, or the way an XML, HTML or PHP file starts.
        fn language_from_first_line(text: &[u8]) -> u32;

        /// Converts the case of UTF-8 text. `seed` drives the random case.
        fn convert_case(text: &[u8], case_: TextCase, seed: u64) -> Vec<u8>;

        /// Sorts a block of whole lines; see `text_ops.rs` for the arguments.
        #[allow(clippy::too_many_arguments)]
        fn sort_lines(
            text: &[u8],
            eol: &str,
            entire_document: bool,
            sort: LineSort,
            descending: bool,
            from_column: usize,
            to_column: usize,
            seed: u64,
        ) -> LinesResult;

        /// Removes lines that occurred before in a block of whole lines.
        fn remove_duplicate_lines(text: &[u8], eol: &str, entire_document: bool) -> LinesResult;

        /// Removes lines that repeat the line before them.
        fn remove_consecutive_duplicate_lines(text: &[u8], ends_document: bool) -> LinesResult;

        /// Removes empty lines, and with `blank_too` lines of spaces and tabs.
        fn remove_empty_lines(text: &[u8], blank_too: bool, ends_document: bool) -> LinesResult;

        /// Removes spaces and tabs from the start or the end of each line.
        fn trim_lines(text: &[u8], leading: bool, trailing: bool) -> LinesResult;

        /// Converts between tabs and spaces in a block of whole lines. The
        /// caret is given and returned as a line of the block and a byte
        /// offset into that line.
        fn convert_tabs(text: &[u8], tab_width: usize, conversion: TabConversion, caret_line: usize, caret_offset: usize) -> TabsResult;

        /// The comment symbols of a language, by its Language menu command.
        fn language_comments(command: u32) -> CommentSymbols;

        /// Comments, uncomments or toggles each line of a block; with `wrap`
        /// by putting the start and end symbols around each line. See
        /// `text_ops.rs` for the arguments.
        fn comment_lines(
            block: &[u8],
            selection_start: usize,
            selection_end: usize,
            mode: CommentMode,
            symbols: &CommentSymbols,
            wrap: bool,
        ) -> CommentResult;

        /// Formats a date and time with a Windows picture such as
        /// "yyyy-MM-dd HH:mm:ss".
        fn format_date_time(picture: &str, year: i32, month: u32, day: u32, hour: u32, minute: u32, second: u32) -> String;

        /// Whether the last parameter of an editor message is text.
        fn macro_message_carries_text(message: u32) -> bool;

        /// Adds an action the editing component reported while recording to
        /// a macro. `text` is the text the message carries or, for a paste,
        /// the text that was pasted.
        fn macro_record_message(
            steps: &mut Vec<MacroStep>,
            message: u32,
            wparam: usize,
            lparam: isize,
            text: &[u8],
            windows_eol: bool,
        );

        /// Adds a menu command to a macro if macros record it; says whether.
        fn macro_record_command(steps: &mut Vec<MacroStep>, command: u32) -> bool;

        /// `saved` says that the recorded macro has been saved already;
        /// `has_saved_macros` that there are saved macros to run.
        fn macro_command_states(recording: bool, has_macro: bool, saved: bool, has_saved_macros: bool) -> MacroCommandStates;

        /// The keys a macro's shortcut can use, "None" first.
        fn shortcut_keys() -> Vec<ShortcutKey>;

        /// A shortcut as menus show it, "Ctrl+Alt+M"; empty without a key.
        fn shortcut_text(ctrl: bool, alt: bool, shift: bool, key: u32) -> String;

        fn shortcut_problem(ctrl: bool, alt: bool, shift: bool, key: u32) -> ShortcutProblem;

        /// A macro to keep, with a copy of the steps.
        #[allow(clippy::ptr_arg)]
        fn saved_macro(name: &str, ctrl: bool, alt: bool, shift: bool, key: u32, steps: &Vec<MacroStep>) -> SavedMacro;

        /// The saved macros a first visit starts with.
        fn default_saved_macros() -> Vec<SavedMacro>;

        /// Takes the macro at `index` off the list.
        fn saved_macros_remove(macros: &mut Vec<SavedMacro>, index: usize);

        /// The saved macros as one text to keep in the browser, and back.
        /// What cannot be read or may not be in a macro is left out.
        #[allow(clippy::ptr_arg)]
        fn saved_macros_to_text(macros: &Vec<SavedMacro>) -> String;
        fn saved_macros_from_text(text: &str) -> Vec<SavedMacro>;

        /// The text of a `PastedText` step with the document's line endings.
        fn macro_pasted_text(text: &[u8], eol: EolMode) -> Vec<u8>;

        /// Starts "run until the end of file" from the caret's line.
        fn run_until_eof_start(line_count: i64, current_line: i64) -> RunUntilEof;

        /// After each run of the macro: whether to run it once more.
        fn run_until_eof_again(state: &mut RunUntilEof, line_count: i64, current_line: i64) -> bool;

        /// Detects a file's encoding and line endings and converts it to UTF-8.
        fn decode_file(bytes: &[u8]) -> DecodedFile;

        /// Converts the editor's UTF-8 text to the bytes to store in a file.
        fn encode_file(text: &[u8], encoding: FileEncoding) -> Vec<u8>;
    }
}
