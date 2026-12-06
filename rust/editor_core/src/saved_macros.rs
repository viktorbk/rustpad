//! Macros kept under a name, with an optional shortcut, between visits.
//!
//! Notepad++ keeps them in `shortcuts.xml`; a browser gives a page one text
//! per key to store, and the list is kept as such a text here. The shortcut is
//! held the way Notepad++ holds it: Ctrl, Alt, Shift and a Windows key code.

use crate::ffi::{MacroStep, MacroStepKind, SavedMacro, ShortcutKey, ShortcutProblem};
use crate::macro_data::{PLAIN_MESSAGES, RECORDED_COMMANDS, TEXT_MESSAGES};
use crate::macros::NEWER_PLAIN_MESSAGES;
use crate::menu_data::id;

/// First line of the stored text. The number goes up when the format changes.
const HEADER: &str = "RustPad++ macros 1";

const NO_KEY: u32 = 0;
const KEY_F1: u32 = 0x70;
const KEY_F4: u32 = 0x73;
const KEY_F12: u32 = 0x7B;
const KEY_TAB: u32 = 0x09;
const KEY_PAGE_UP: u32 = 0x21;
const KEY_PAGE_DOWN: u32 = 0x22;

/// The keys with a name of their own, by Windows key code and under the name
/// Notepad++ shows.
const NAMED_KEYS: &[(u32, &str)] = &[
    (0x08, "Backspace"),
    (KEY_TAB, "Tab"),
    (0x0D, "Enter"),
    (0x1B, "Esc"),
    (0x20, "Spacebar"),
    (KEY_PAGE_UP, "Page up"),
    (KEY_PAGE_DOWN, "Page down"),
    (0x23, "End"),
    (0x24, "Home"),
    (0x25, "Left"),
    (0x26, "Up"),
    (0x27, "Right"),
    (0x28, "Down"),
    (0x2D, "INS"),
    (0x2E, "DEL"),
];

/// The keys a macro's shortcut can use, in the order Notepad++ lists them:
/// "None", the named keys, the digits, the letters, F1 to F12. Notepad++
/// offers the number pad and the punctuation keys as well; a browser does not
/// tell those apart the same way on every keyboard, so they are left out.
pub fn shortcut_keys() -> Vec<ShortcutKey> {
    let key = |code: u32, name: String| ShortcutKey { code, name };
    let mut keys = vec![key(NO_KEY, "None".to_owned())];
    keys.extend(NAMED_KEYS.iter().map(|(code, name)| key(*code, (*name).to_owned())));
    // Digits and letters have the code of their character.
    keys.extend(('0'..='9').chain('A'..='Z').map(|character| key(character as u32, character.to_string())));
    keys.extend((KEY_F1..=KEY_F12).map(|code| key(code, format!("F{}", code - KEY_F1 + 1))));
    keys
}

fn key_name(key: u32) -> Option<String> {
    shortcut_keys().into_iter().find(|known| known.code == key && key != NO_KEY).map(|known| known.name)
}

/// The shortcut as menus show it, "Ctrl+Alt+Shift+M"; empty without a key.
pub fn shortcut_text(ctrl: bool, alt: bool, shift: bool, key: u32) -> String {
    let Some(name) = key_name(key) else {
        return String::new();
    };
    let modifiers = [(ctrl, "Ctrl"), (alt, "Alt"), (shift, "Shift")];
    let mut parts: Vec<&str> = modifiers.iter().filter(|(held, _)| *held).map(|(_, name)| *name).collect();
    parts.push(&name);
    parts.join("+")
}

/// Why a key combination cannot be a macro's shortcut in a browser, if it
/// cannot. No key at all is fine: the macro then has no shortcut.
pub fn shortcut_problem(ctrl: bool, alt: bool, shift: bool, key: u32) -> ShortcutProblem {
    if key == NO_KEY {
        return ShortcutProblem::None;
    }
    if key_name(key).is_none() {
        return ShortcutProblem::UnknownKey;
    }
    let function_key = (KEY_F1..=KEY_F12).contains(&key);
    // Without Ctrl or Alt the key is needed for typing and moving about.
    if !ctrl && !alt && !function_key {
        return ShortcutProblem::NeedsCtrlOrAlt;
    }
    // Keys for the browser's own tabs and windows never reach a page.
    let letter = |character: char| key == character as u32;
    let kept = (ctrl && !alt && (letter('N') || letter('T') || letter('W')))
        || (ctrl && !alt && (key == KEY_TAB || key == KEY_F4))
        || (ctrl && !alt && !shift && (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN))
        || (alt && !ctrl && key == KEY_F4);
    if kept { ShortcutProblem::KeptByBrowser } else { ShortcutProblem::None }
}

/// A macro to keep: the steps are copied.
pub fn saved_macro(name: &str, ctrl: bool, alt: bool, shift: bool, key: u32, steps: &Vec<MacroStep>) -> SavedMacro {
    SavedMacro { name: name.to_owned(), ctrl, alt, shift, key, steps: steps.clone() }
}

/// Takes the macro at `index` off the list.
pub fn saved_macros_remove(macros: &mut Vec<SavedMacro>, index: usize) {
    if index < macros.len() {
        macros.remove(index);
    }
}

/// The macros a first visit starts with. Notepad++ comes with this one.
pub fn default_saved_macros() -> Vec<SavedMacro> {
    let command = |command: u32| MacroStep {
        kind: MacroStepKind::Command,
        message: command,
        wparam: 0,
        lparam: 0,
        text: Vec::new(),
    };
    vec![SavedMacro {
        name: "Trim Trailing Space and Save".to_owned(),
        ctrl: false,
        alt: true,
        shift: true,
        key: 'S' as u32,
        steps: vec![command(id::IDM_EDIT_TRIMTRAILING), command(id::IDM_FILE_SAVE)],
    }]
}

/// Whether a step read from storage is one a macro may hold. Stored text can
/// be changed from outside the app, and a step is a message sent to the
/// editing component: only the ones recording can produce are let through,
/// as Notepad++ does with its `shortcuts.xml`.
fn step_is_playable(step: &MacroStep) -> bool {
    match step.kind {
        MacroStepKind::Message => PLAIN_MESSAGES.contains(&step.message) || NEWER_PLAIN_MESSAGES.contains(&step.message),
        MacroStepKind::TextMessage => TEXT_MESSAGES.contains(&step.message),
        MacroStepKind::Command => RECORDED_COMMANDS.contains(&step.message),
        MacroStepKind::PastedText => true,
        _ => false,
    }
}

/// Bytes that would end a line or a field, and the escape sign itself, are
/// written as `%XX`; so is everything outside plain ASCII, which keeps the
/// stored text free of anything a browser's storage might alter.
fn escape(bytes: &[u8]) -> String {
    let mut text = String::with_capacity(bytes.len());
    for byte in bytes {
        if byte.is_ascii_graphic() && *byte != b'%' {
            text.push(*byte as char);
        } else {
            text.push_str(&format!("%{byte:02X}"));
        }
    }
    text
}

fn unescape(text: &str) -> Option<Vec<u8>> {
    let bytes = text.as_bytes();
    let mut result = Vec::with_capacity(bytes.len());
    let mut at = 0;
    while at < bytes.len() {
        if bytes[at] == b'%' {
            let digits = text.get(at + 1..at + 3)?;
            result.push(u8::from_str_radix(digits, 16).ok()?);
            at += 3;
        } else {
            result.push(bytes[at]);
            at += 1;
        }
    }
    Some(result)
}

/// The list of saved macros as one text to store.
///
/// One line per macro, `macro <Ctrl><Alt><Shift> <key> <name>` with 0 or 1
/// for each modifier, followed by one line per step:
/// `message <number> <wparam> <lparam>`, `text <number> <wparam> <text>`,
/// `command <id>` or `paste <text>`. Names and texts are escaped.
pub fn saved_macros_to_text(macros: &Vec<SavedMacro>) -> String {
    let flag = |held: bool| if held { '1' } else { '0' };
    let mut lines = vec![HEADER.to_owned()];
    for saved in macros {
        lines.push(format!(
            "macro {}{}{} {} {}",
            flag(saved.ctrl),
            flag(saved.alt),
            flag(saved.shift),
            saved.key,
            escape(saved.name.as_bytes())
        ));
        for step in &saved.steps {
            lines.push(match step.kind {
                MacroStepKind::TextMessage => format!("text {} {} {}", step.message, step.wparam, escape(&step.text)),
                MacroStepKind::Command => format!("command {}", step.message),
                MacroStepKind::PastedText => format!("paste {}", escape(&step.text)),
                _ => format!("message {} {} {}", step.message, step.wparam, step.lparam),
            });
        }
    }
    lines.join("\n")
}

fn parse_step(line: &str) -> Option<MacroStep> {
    let mut fields = line.split(' ');
    let step = match fields.next()? {
        "message" => MacroStep {
            kind: MacroStepKind::Message,
            message: fields.next()?.parse().ok()?,
            wparam: fields.next()?.parse().ok()?,
            lparam: fields.next()?.parse().ok()?,
            text: Vec::new(),
        },
        "text" => MacroStep {
            kind: MacroStepKind::TextMessage,
            message: fields.next()?.parse().ok()?,
            wparam: fields.next()?.parse().ok()?,
            lparam: 0,
            text: unescape(fields.next().unwrap_or(""))?,
        },
        "command" => MacroStep {
            kind: MacroStepKind::Command,
            message: fields.next()?.parse().ok()?,
            wparam: 0,
            lparam: 0,
            text: Vec::new(),
        },
        "paste" => MacroStep {
            kind: MacroStepKind::PastedText,
            message: crate::macro_data::sci::PASTE,
            wparam: 0,
            lparam: 0,
            text: unescape(fields.next().unwrap_or(""))?,
        },
        _ => return None,
    };
    (fields.next().is_none() && step_is_playable(&step)).then_some(step)
}

fn parse_macro(line: &str) -> Option<SavedMacro> {
    let mut fields = line.split(' ');
    if fields.next()? != "macro" {
        return None;
    }
    let modifiers = fields.next()?.as_bytes();
    let held = |index: usize| match modifiers.get(index) {
        Some(b'1') => Some(true),
        Some(b'0') => Some(false),
        _ => None,
    };
    let (ctrl, alt, shift) = (held(0)?, held(1)?, held(2)?);
    let key: u32 = fields.next()?.parse().ok()?;
    let name = String::from_utf8(unescape(fields.next().unwrap_or(""))?).ok()?;
    let valid = modifiers.len() == 3 && fields.next().is_none() && !name.is_empty();
    valid.then_some(SavedMacro { name, ctrl, alt, shift, key, steps: Vec::new() })
}

/// The saved macros in a stored text. What cannot be read is left out: a
/// macro with a line that makes no sense or a step it may not hold is dropped
/// as a whole, and so is a shortcut that cannot work, leaving the macro
/// without one.
pub fn saved_macros_from_text(text: &str) -> Vec<SavedMacro> {
    let mut lines = text.lines();
    if lines.next() != Some(HEADER) {
        return Vec::new();
    }
    let mut macros: Vec<SavedMacro> = Vec::new();
    // Whether the macro being read is still sound.
    let mut sound = false;
    for line in lines.filter(|line| !line.is_empty()) {
        if line.starts_with("macro ") {
            sound = false;
            if let Some(mut saved) = parse_macro(line) {
                if shortcut_problem(saved.ctrl, saved.alt, saved.shift, saved.key) != ShortcutProblem::None {
                    (saved.ctrl, saved.alt, saved.shift, saved.key) = (false, false, false, NO_KEY);
                }
                macros.push(saved);
                sound = true;
            }
        } else if sound {
            match parse_step(line) {
                Some(step) => macros.last_mut().expect("a macro is being read").steps.push(step),
                None => {
                    macros.pop();
                    sound = false;
                }
            }
        }
    }
    macros.retain(|saved| !saved.steps.is_empty());
    macros
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::macro_data::sci;

    const LINEDOWN: u32 = 2300;
    const SETTEXT: u32 = 2181;

    fn step(kind: MacroStepKind, message: u32, text: &str) -> MacroStep {
        MacroStep { kind, message, wparam: 0, lparam: 0, text: text.as_bytes().to_vec() }
    }

    fn sample() -> Vec<SavedMacro> {
        vec![
            SavedMacro {
                name: "Prefix a line – æøå 100%".to_owned(),
                ctrl: true,
                alt: true,
                shift: false,
                key: 'M' as u32,
                steps: vec![
                    step(MacroStepKind::TextMessage, sci::REPLACESEL, "- 50% of\tit\n"),
                    MacroStep { kind: MacroStepKind::Message, message: LINEDOWN, wparam: 3, lparam: -1, text: Vec::new() },
                    step(MacroStepKind::Command, id::IDM_EDIT_UPPERCASE, ""),
                    step(MacroStepKind::PastedText, sci::PASTE, "one\ntwo"),
                ],
            },
            SavedMacro {
                name: "No shortcut".to_owned(),
                ctrl: false,
                alt: false,
                shift: false,
                key: NO_KEY,
                steps: vec![step(MacroStepKind::Message, sci::NEWLINE, "")],
            },
        ]
    }

    fn summary(macros: &[SavedMacro]) -> Vec<(String, bool, bool, bool, u32, Vec<(MacroStepKind, u32, usize, isize, Vec<u8>)>)> {
        macros
            .iter()
            .map(|saved| {
                let steps = saved.steps.iter().map(|step| (step.kind, step.message, step.wparam, step.lparam, step.text.clone())).collect();
                (saved.name.clone(), saved.ctrl, saved.alt, saved.shift, saved.key, steps)
            })
            .collect()
    }

    #[test]
    fn stored_macros_read_back_as_they_were() {
        let text = saved_macros_to_text(&sample());
        assert!(text.is_ascii() && text.starts_with(HEADER));
        assert_eq!(summary(&saved_macros_from_text(&text)), summary(&sample()));
        // An empty list is a list too: it must not be taken for "never stored".
        let none = saved_macros_to_text(&Vec::new());
        assert_eq!(none, HEADER);
        assert!(saved_macros_from_text(&none).is_empty());
    }

    #[test]
    fn the_stored_text_looks_like_this() {
        let text = saved_macros_to_text(&sample());
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(lines[1], "macro 110 77 Prefix%20a%20line%20%E2%80%93%20%C3%A6%C3%B8%C3%A5%20100%25");
        assert_eq!(lines[2], "text 2170 0 -%2050%25%20of%09it%0A");
        assert_eq!(lines[3], "message 2300 3 -1");
        assert_eq!(lines[4], format!("command {}", id::IDM_EDIT_UPPERCASE));
        assert_eq!(lines[5], "paste one%0Atwo");
        assert_eq!(lines[6], "macro 000 0 No%20shortcut");
    }

    #[test]
    fn text_that_is_not_a_macro_list_gives_none() {
        for text in ["", "something else", "RustPad++ macros 2\nmacro 000 0 x\ncommand 42024", "{\"macros\": []}"] {
            assert!(saved_macros_from_text(text).is_empty(), "{text}");
        }
    }

    #[test]
    fn a_macro_that_cannot_be_read_is_dropped_and_the_others_stay() {
        let good = "macro 000 0 Good\ncommand 42024";
        for bad in [
            "macro 000 0 Bad\nmessage 2300 x 0",        // not a number
            "macro 000 0 Bad\nmessage 2300 0",          // a field short
            "macro 000 0 Bad\nmessage 2300 0 0 9",      // a field too many
            "macro 000 0 Bad\ntext 2170 0 %G1",         // a broken escape
            "macro 000 0 Bad\nfly 1 2 3",               // no such step
            "macro 000 0 Bad",                          // no steps
            "macro 00 0 Bad\ncommand 42024",            // modifiers short
            "macro 000 0 \ncommand 42024",              // no name
            "macro 000 zero Bad\ncommand 42024",        // key is no number
        ] {
            let text = format!("{HEADER}\n{bad}\n{good}\n{bad}");
            let names: Vec<String> = saved_macros_from_text(&text).into_iter().map(|saved| saved.name).collect();
            assert_eq!(names, ["Good"], "{bad}");
        }
    }

    #[test]
    fn steps_a_macro_may_not_hold_are_not_let_in() {
        // Stored text can be edited from outside: only what recording can produce is replayed.
        let set_text = format!("{HEADER}\nmacro 000 0 Sneaky\ntext {SETTEXT} 0 gone");
        assert!(saved_macros_from_text(&set_text).is_empty());
        let open_file = format!("{HEADER}\nmacro 000 0 Sneaky\ncommand {}", id::IDM_FILE_OPEN);
        assert!(saved_macros_from_text(&open_file).is_empty());
        let as_plain = format!("{HEADER}\nmacro 000 0 Sneaky\nmessage {} 0 123456", sci::REPLACESEL);
        assert!(saved_macros_from_text(&as_plain).is_empty(), "a text message with a number for its text");
        // Save is not recorded here but is in Notepad++'s list, and its own macro uses it.
        let save = format!("{HEADER}\nmacro 000 0 Fine\ncommand {}", id::IDM_FILE_SAVE);
        assert_eq!(saved_macros_from_text(&save).len(), 1);
    }

    #[test]
    fn a_stored_shortcut_that_cannot_work_is_taken_off_the_macro() {
        // Ctrl+W, a plain A, and a key code that is no key.
        let text = format!("{HEADER}\nmacro 100 87 Close%20me\ncommand 42024\nmacro 000 65 Plain%20A\ncommand 42024\nmacro 110 999 Odd%20key\ncommand 42024");
        let macros = saved_macros_from_text(&text);
        assert_eq!(macros.len(), 3);
        assert!(macros.iter().all(|saved| saved.key == NO_KEY && !saved.ctrl && !saved.alt && !saved.shift));
    }

    #[test]
    fn shortcut_names_follow_notepad_plus_plus() {
        assert_eq!(shortcut_text(true, false, false, 'M' as u32), "Ctrl+M");
        assert_eq!(shortcut_text(true, true, true, 'S' as u32), "Ctrl+Alt+Shift+S");
        assert_eq!(shortcut_text(false, true, true, 'S' as u32), "Alt+Shift+S");
        assert_eq!(shortcut_text(false, false, false, 0x74), "F5");
        assert_eq!(shortcut_text(true, false, false, 0x21), "Ctrl+Page up");
        assert_eq!(shortcut_text(true, false, false, 0x2E), "Ctrl+DEL");
        assert_eq!(shortcut_text(true, false, false, '7' as u32), "Ctrl+7");
        assert_eq!(shortcut_text(true, true, false, NO_KEY), "");
        assert_eq!(shortcut_text(true, false, false, 999), "");
    }

    #[test]
    fn the_key_list_starts_with_none_and_has_no_doubles() {
        let keys = shortcut_keys();
        assert_eq!((keys[0].code, keys[0].name.as_str()), (NO_KEY, "None"));
        assert_eq!(keys.len(), 1 + NAMED_KEYS.len() + 10 + 26 + 12);
        let mut codes: Vec<u32> = keys.iter().map(|key| key.code).collect();
        codes.sort_unstable();
        codes.dedup();
        assert_eq!(codes.len(), keys.len());
        assert_eq!(keys.last().map(|key| key.name.as_str()), Some("F12"));
    }

    #[test]
    fn shortcuts_that_cannot_work_in_a_browser() {
        let problem = |ctrl, alt, shift, key: char| shortcut_problem(ctrl, alt, shift, key as u32);
        assert_eq!(shortcut_problem(false, false, false, NO_KEY), ShortcutProblem::None);
        assert_eq!(problem(true, false, false, 'M'), ShortcutProblem::None);
        assert_eq!(problem(false, true, true, 'S'), ShortcutProblem::None);
        assert_eq!(shortcut_problem(false, false, false, 0x74), ShortcutProblem::None, "F5 alone");
        // Typing keys need Ctrl or Alt; Shift alone still types.
        assert_eq!(problem(false, false, false, 'A'), ShortcutProblem::NeedsCtrlOrAlt);
        assert_eq!(problem(false, false, true, 'A'), ShortcutProblem::NeedsCtrlOrAlt);
        assert_eq!(shortcut_problem(false, false, false, 0x0D), ShortcutProblem::NeedsCtrlOrAlt, "Enter");
        // The browser's own.
        for (ctrl, alt, shift, key) in [(true, false, false, 'N'), (true, false, true, 'N'), (true, false, false, 'T'), (true, false, false, 'W')] {
            assert_eq!(problem(ctrl, alt, shift, key), ShortcutProblem::KeptByBrowser, "{key}");
        }
        assert_eq!(shortcut_problem(true, false, false, KEY_PAGE_DOWN), ShortcutProblem::KeptByBrowser);
        assert_eq!(shortcut_problem(false, true, false, KEY_F4), ShortcutProblem::KeptByBrowser, "Alt+F4");
        // With Alt as well they are the app's, as for New and Close.
        assert_eq!(problem(true, true, false, 'N'), ShortcutProblem::None);
        assert_eq!(shortcut_problem(true, true, false, KEY_PAGE_DOWN), ShortcutProblem::None);
        assert_eq!(shortcut_problem(true, false, false, 999), ShortcutProblem::UnknownKey);
    }

    #[test]
    fn the_macro_notepad_plus_plus_comes_with() {
        let macros = default_saved_macros();
        assert_eq!(macros.len(), 1);
        assert_eq!(macros[0].name, "Trim Trailing Space and Save");
        assert_eq!(shortcut_text(macros[0].ctrl, macros[0].alt, macros[0].shift, macros[0].key), "Alt+Shift+S");
        assert_eq!(shortcut_problem(macros[0].ctrl, macros[0].alt, macros[0].shift, macros[0].key), ShortcutProblem::None);
        // It survives being stored: both of its commands are ones a macro may hold.
        assert_eq!(summary(&saved_macros_from_text(&saved_macros_to_text(&macros))), summary(&macros));
    }

    #[test]
    fn a_macro_can_be_taken_off_the_list() {
        let mut macros = sample();
        saved_macros_remove(&mut macros, 5);
        assert_eq!(macros.len(), 2);
        saved_macros_remove(&mut macros, 0);
        assert_eq!(macros.iter().map(|saved| saved.name.as_str()).collect::<Vec<_>>(), ["No shortcut"]);
    }

    #[test]
    fn a_kept_macro_has_its_own_copy_of_the_steps() {
        let mut steps = vec![step(MacroStepKind::Message, LINEDOWN, "")];
        let kept = saved_macro("Down", true, false, false, 'D' as u32, &steps);
        steps.clear();
        assert_eq!((kept.name.as_str(), kept.steps.len(), kept.key), ("Down", 1, 'D' as u32));
    }
}
