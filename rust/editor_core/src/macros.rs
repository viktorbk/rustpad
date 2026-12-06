//! Macros: what the user does in the editor, recorded and played back.
//!
//! While it records, the editing component reports each action that can be
//! replayed as a message with two parameters; menu commands come in by their
//! ids. What may go into a macro and how a recorded step is tidied up follow
//! Notepad++ (`recordedMacroStep`, `Notepad_plus::notify`,
//! `Notepad_plus::command`). The lists are in `macro_data.rs`, generated from
//! its sources.

use crate::ffi::{EolMode, MacroCommandStates, MacroStep, MacroStepKind, RunUntilEof};
use crate::macro_data::{PLAIN_MESSAGES, RECORDED_COMMANDS, TEXT_MESSAGES, sci};
use crate::menu_data::id;

/// Messages the editing component reports that Notepad++'s list does not
/// have yet. Their parameters are numbers.
pub const NEWER_PLAIN_MESSAGES: &[u32] = &[sci::CUTALLOWLINE, sci::LINEINDENT, sci::LINEDEDENT, sci::LINEREVERSE];

/// Messages that put text on the clipboard.
const COPYING_MESSAGES: &[u32] =
    &[sci::COPY, sci::CUT, sci::LINECOPY, sci::LINECUT, sci::COPYALLOWLINE, sci::CUTALLOWLINE];

/// Commands Notepad++ records that are left out here. They finish later, once
/// a file has been written or read or a question has been answered, and the
/// next step of a macro must not run before they have.
const COMMANDS_THAT_FINISH_LATER: &[u32] = &[
    id::IDM_FILE_CLOSE,
    id::IDM_FILE_CLOSEALL,
    id::IDM_FILE_CLOSEALL_BUT_CURRENT,
    id::IDM_FILE_CLOSEALL_BUT_PINNED,
    id::IDM_FILE_CLOSEALL_TOLEFT,
    id::IDM_FILE_CLOSEALL_TORIGHT,
    id::IDM_FILE_CLOSEALL_UNCHANGED,
    id::IDM_FILE_SAVE,
    id::IDM_FILE_SAVEALL,
    id::IDM_FILE_RELOAD,
];

/// Whether the last parameter of an editor message is text.
pub fn macro_message_carries_text(message: u32) -> bool {
    TEXT_MESSAGES.contains(&message)
}

fn plain(message: u32, wparam: usize, lparam: isize) -> MacroStep {
    MacroStep { kind: MacroStepKind::Message, message, wparam, lparam, text: Vec::new() }
}

/// Adds an action the editing component reported to a macro. `text` is the
/// text the message carries (see `macro_message_carries_text`) or, for a
/// paste, the text that was pasted. Messages a macro cannot replay are left
/// out.
pub fn macro_record_message(
    steps: &mut Vec<MacroStep>,
    message: u32,
    wparam: usize,
    lparam: isize,
    text: &[u8],
    windows_eol: bool,
) {
    if message == sci::PASTE {
        // Text the macro copied itself is pasted as whatever that step
        // copies when the macro runs. Any other paste brought text in from
        // outside the macro: that text is kept, because a page cannot read
        // the clipboard later without the browser asking the user.
        let copied_in_macro =
            steps.iter().any(|step| step.kind == MacroStepKind::Message && COPYING_MESSAGES.contains(&step.message));
        if copied_in_macro {
            steps.push(plain(message, wparam, lparam));
        } else if !text.is_empty() {
            steps.push(MacroStep {
                kind: MacroStepKind::PastedText,
                message,
                wparam: 0,
                lparam: 0,
                text: with_line_feeds(text),
            });
        }
    } else if TEXT_MESSAGES.contains(&message) {
        // A line end typed as text becomes "new line", which puts in the line
        // ending of the document the macro runs in. With Windows line endings
        // it arrives as two characters and must still be one new line.
        if message == sci::REPLACESEL && (text == b"\n" || text == b"\r") {
            let after_new_line =
                steps.last().is_some_and(|last| last.kind == MacroStepKind::Message && last.message == sci::NEWLINE);
            if windows_eol && text == b"\n" && after_new_line {
                steps.pop();
            }
            steps.push(plain(sci::NEWLINE, 0, 0));
        } else {
            steps.push(MacroStep { kind: MacroStepKind::TextMessage, message, wparam, lparam: 0, text: text.to_vec() });
        }
    } else if PLAIN_MESSAGES.contains(&message) || NEWER_PLAIN_MESSAGES.contains(&message) {
        steps.push(plain(message, wparam, lparam));
    }
}

/// Adds a menu command to a macro, if it is one macros record. Returns whether
/// it was added; what such a command does in the editor is then not recorded
/// a second time.
pub fn macro_record_command(steps: &mut Vec<MacroStep>, command: u32) -> bool {
    let recorded = RECORDED_COMMANDS.contains(&command) && !COMMANDS_THAT_FINISH_LATER.contains(&command);
    if recorded {
        steps.push(MacroStep { kind: MacroStepKind::Command, message: command, wparam: 0, lparam: 0, text: Vec::new() });
    }
    recorded
}

/// Which of the Macro menu's commands are available. `saved` says that the
/// recorded macro has been saved already, which Notepad++ lets happen once;
/// `has_saved_macros` that there are saved macros, which can be run many
/// times too.
pub fn macro_command_states(recording: bool, has_macro: bool, saved: bool, has_saved_macros: bool) -> MacroCommandStates {
    let can_play = has_macro && !recording;
    MacroCommandStates {
        start: !recording,
        stop: recording,
        playback: can_play,
        save: can_play && !saved,
        run_multiple: !recording && (has_macro || has_saved_macros),
    }
}

/// Pasted text is kept with line feeds and gets the line endings of the
/// document it is put into, as a paste does.
fn with_line_feeds(text: &[u8]) -> Vec<u8> {
    let mut result = Vec::with_capacity(text.len());
    let mut bytes = text.iter().copied().peekable();
    while let Some(byte) = bytes.next() {
        if byte == b'\r' {
            if bytes.peek() == Some(&b'\n') {
                bytes.next();
            }
            result.push(b'\n');
        } else {
            result.push(byte);
        }
    }
    result
}

/// The text of a `PastedText` step with the line endings of the document.
pub fn macro_pasted_text(text: &[u8], eol: EolMode) -> Vec<u8> {
    let line_end: &[u8] = match eol {
        EolMode::Windows => b"\r\n",
        EolMode::Macintosh => b"\r",
        _ => b"\n",
    };
    let mut result = Vec::with_capacity(text.len());
    for byte in text {
        if *byte == b'\n' {
            result.extend_from_slice(line_end);
        } else {
            result.push(*byte);
        }
    }
    result
}

/// Starts "run until the end of file": the macro is run again and again for as
/// long as it moves steadily through the document. `current_line` is the line
/// of the caret, counted from zero.
pub fn run_until_eof_start(line_count: i64, current_line: i64) -> RunUntilEof {
    RunUntilEof {
        last_line: line_count - 1,
        current_line,
        runs: 0,
        cursor_moved_up: false,
        delta_last_line: 0,
        delta_current_line: 0,
    }
}

/// Call after each run of the macro; returns whether to run it once more.
/// This is Notepad++'s rule (`WM_MACRODLGRUNMACRO`), kept step for step: stop
/// when the caret no longer changes line, when it has passed the last line or
/// the first, or when it turns round without the document getting shorter.
pub fn run_until_eof_again(state: &mut RunUntilEof, line_count: i64, current_line: i64) -> bool {
    state.runs += 1;
    if state.runs > 2 && state.cursor_moved_up != (state.delta_current_line < 0) && state.delta_last_line >= 0 {
        return false;
    }
    state.cursor_moved_up = state.delta_current_line < 0;
    state.delta_last_line = line_count - 1 - state.last_line;
    state.delta_current_line = current_line - state.current_line;

    if state.delta_current_line == 0 && state.delta_last_line >= 0 {
        return false;
    }
    // The last line only follows the document while what remains is shrinking;
    // otherwise the end might never be reached.
    if state.delta_last_line < state.delta_current_line {
        state.last_line += state.delta_last_line;
    }
    state.current_line += state.delta_current_line;

    let at_an_end = state.current_line > state.last_line
        || state.current_line < 0
        || (state.delta_current_line == 0
            && state.current_line == 0
            && (state.delta_last_line >= 0 || state.cursor_moved_up));
    !at_an_end
}

#[cfg(test)]
mod tests {
    use super::*;

    const CHARLEFT: u32 = 2304;
    const LINEDOWN: u32 = 2300;
    const SETTEXT: u32 = 2181;

    fn record(steps: &mut Vec<MacroStep>, message: u32, text: &str) {
        macro_record_message(steps, message, 0, 0, text.as_bytes(), true);
    }

    fn kinds(steps: &[MacroStep]) -> Vec<(MacroStepKind, u32, String)> {
        steps.iter().map(|step| (step.kind, step.message, String::from_utf8_lossy(&step.text).into_owned())).collect()
    }

    #[test]
    fn typed_text_and_caret_moves_are_recorded() {
        let mut steps = Vec::new();
        record(&mut steps, sci::REPLACESEL, "a");
        macro_record_message(&mut steps, LINEDOWN, 0, 0, b"", true);
        assert_eq!(
            kinds(&steps),
            [(MacroStepKind::TextMessage, sci::REPLACESEL, "a".to_owned()), (MacroStepKind::Message, LINEDOWN, String::new())]
        );
        assert!(macro_message_carries_text(sci::REPLACESEL));
        assert!(!macro_message_carries_text(LINEDOWN));
    }

    #[test]
    fn messages_a_macro_cannot_replay_are_left_out() {
        let mut steps = Vec::new();
        macro_record_message(&mut steps, SETTEXT, 0, 0, b"", true);
        macro_record_message(&mut steps, 0, 0, 0, b"", true);
        assert!(steps.is_empty());
        // Reported by the editing component, though Notepad++ does not list them yet.
        macro_record_message(&mut steps, sci::LINEINDENT, 0, 0, b"", true);
        assert_eq!(steps.len(), 1);
    }

    #[test]
    fn a_line_end_typed_as_text_becomes_a_new_line() {
        let mut steps = Vec::new();
        record(&mut steps, sci::REPLACESEL, "\n");
        assert_eq!(kinds(&steps), [(MacroStepKind::Message, sci::NEWLINE, String::new())]);

        // Carriage return and line feed of one Windows line ending: one new line.
        let mut steps = Vec::new();
        record(&mut steps, sci::REPLACESEL, "\r");
        record(&mut steps, sci::REPLACESEL, "\n");
        assert_eq!(kinds(&steps), [(MacroStepKind::Message, sci::NEWLINE, String::new())]);

        // In a document with other line endings they are two.
        let mut steps = Vec::new();
        macro_record_message(&mut steps, sci::REPLACESEL, 0, 0, b"\r", false);
        macro_record_message(&mut steps, sci::REPLACESEL, 0, 0, b"\n", false);
        assert_eq!(steps.len(), 2);

        // Text that merely contains a line end stays text.
        let mut steps = Vec::new();
        record(&mut steps, sci::REPLACESEL, "a\n");
        assert_eq!(kinds(&steps), [(MacroStepKind::TextMessage, sci::REPLACESEL, "a\n".to_owned())]);
    }

    #[test]
    fn a_paste_from_outside_keeps_its_text() {
        let mut steps = Vec::new();
        record(&mut steps, sci::PASTE, "one\r\ntwo\rthree\n");
        assert_eq!(kinds(&steps), [(MacroStepKind::PastedText, sci::PASTE, "one\ntwo\nthree\n".to_owned())]);
        assert_eq!(macro_pasted_text(&steps[0].text, EolMode::Windows), b"one\r\ntwo\r\nthree\r\n");
        assert_eq!(macro_pasted_text(&steps[0].text, EolMode::Unix), b"one\ntwo\nthree\n");
        assert_eq!(macro_pasted_text(&steps[0].text, EolMode::Macintosh), b"one\rtwo\rthree\r");

        // Nothing on the clipboard: nothing to replay.
        let mut steps = Vec::new();
        record(&mut steps, sci::PASTE, "");
        assert!(steps.is_empty());
    }

    #[test]
    fn a_paste_of_what_the_macro_copied_stays_a_paste() {
        for copying in [sci::COPY, sci::CUT, sci::LINECOPY, sci::LINECUT] {
            let mut steps = Vec::new();
            macro_record_message(&mut steps, copying, 0, 0, b"", true);
            macro_record_message(&mut steps, CHARLEFT, 0, 0, b"", true);
            record(&mut steps, sci::PASTE, "what was copied while recording");
            assert_eq!(kinds(&steps)[2], (MacroStepKind::Message, sci::PASTE, String::new()), "{copying}");
        }
    }

    #[test]
    fn commands_notepad_plus_plus_records() {
        let mut steps = Vec::new();
        assert!(macro_record_command(&mut steps, id::IDM_EDIT_UPPERCASE));
        assert!(macro_record_command(&mut steps, id::IDM_EDIT_UNDO));
        assert!(macro_record_command(&mut steps, id::IDM_FILE_NEW));
        assert_eq!(
            kinds(&steps),
            [id::IDM_EDIT_UPPERCASE, id::IDM_EDIT_UNDO, id::IDM_FILE_NEW].map(|command| (MacroStepKind::Command, command, String::new()))
        );
    }

    #[test]
    fn commands_that_are_not_recorded() {
        let mut steps = Vec::new();
        // Never recorded by Notepad++: dialogs, and the macro commands themselves.
        for command in [id::IDM_FILE_OPEN, id::IDM_FILE_SAVEAS, id::IDM_MACRO_PLAYBACKRECORDEDMACRO, id::IDM_ABOUT] {
            assert!(!macro_record_command(&mut steps, command), "{command}");
        }
        // Recorded by Notepad++, but they finish later here.
        for command in [id::IDM_FILE_SAVE, id::IDM_FILE_CLOSE, id::IDM_FILE_RELOAD] {
            assert!(!macro_record_command(&mut steps, command), "{command}");
        }
        assert!(steps.is_empty());
    }

    #[test]
    fn command_states() {
        let all = |states: MacroCommandStates| (states.start, states.stop, states.playback, states.save, states.run_multiple);
        assert_eq!(all(macro_command_states(false, false, false, false)), (true, false, false, false, false));
        assert_eq!(all(macro_command_states(true, true, false, true)), (false, true, false, false, false));
        assert_eq!(all(macro_command_states(false, true, false, false)), (true, false, true, true, true));
        // Saved once, the recorded macro cannot be saved again.
        assert_eq!(all(macro_command_states(false, true, true, true)), (true, false, true, false, true));
        // Nothing recorded, but saved macros to run.
        assert_eq!(all(macro_command_states(false, false, false, true)), (true, false, false, false, true));
    }

    /// Runs a pretend macro until the rule says stop: `run` gets the line count
    /// and the caret line and returns them as the macro leaves them.
    fn runs_until_eof(lines: i64, start_line: i64, run: impl Fn(i64, i64) -> (i64, i64)) -> (u32, i64, i64) {
        let (mut line_count, mut line) = (lines, start_line);
        let mut state = run_until_eof_start(line_count, line);
        for runs in 1..=1000 {
            (line_count, line) = run(line_count, line);
            if !run_until_eof_again(&mut state, line_count, line) {
                return (runs, line_count, line);
            }
        }
        panic!("the rule never stopped the macro");
    }

    #[test]
    fn until_eof_runs_once_for_every_line_from_the_caret_down() {
        // The macro changes its line and moves one line down; on the last line it cannot move.
        let one_line_down = |lines: i64, line: i64| (lines, (line + 1).min(lines - 1));
        assert_eq!(runs_until_eof(5, 0, one_line_down), (5, 5, 4));
        assert_eq!(runs_until_eof(5, 3, one_line_down), (2, 5, 4));
        assert_eq!(runs_until_eof(1, 0, one_line_down), (1, 1, 0));
    }

    #[test]
    fn until_eof_stops_at_once_when_the_caret_stays_on_its_line() {
        assert_eq!(runs_until_eof(5, 2, |lines, line| (lines, line)).0, 1);
        // Even if the macro adds lines elsewhere.
        assert_eq!(runs_until_eof(5, 2, |lines, line| (lines + 1, line)).0, 1);
    }

    #[test]
    fn until_eof_works_upwards_and_with_lines_that_go_away() {
        // Moving up one line at a time ends at the first line.
        let one_line_up = |lines: i64, line: i64| (lines, (line - 1).max(0));
        assert_eq!(runs_until_eof(5, 4, one_line_up), (5, 5, 0));
        // Deleting the current line keeps the caret's line number while the document shrinks.
        let delete_line = |lines: i64, line: i64| ((lines - 1).max(1), line.min((lines - 2).max(0)));
        let (runs, lines, _) = runs_until_eof(5, 0, delete_line);
        assert!(runs >= 4 && lines == 1, "{runs} runs, {lines} lines left");
    }

    #[test]
    fn until_eof_stops_a_macro_that_turns_round() {
        // Down, down, then back up, without the document getting shorter.
        let (mut state, lines) = (run_until_eof_start(10, 0), 10);
        assert!(run_until_eof_again(&mut state, lines, 1));
        assert!(run_until_eof_again(&mut state, lines, 2));
        assert!(run_until_eof_again(&mut state, lines, 1));
        assert!(!run_until_eof_again(&mut state, lines, 0));
    }
}
