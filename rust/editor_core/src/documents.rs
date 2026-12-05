//! Rules for the set of open documents (tabs).

use crate::ffi::{CloseScope, EolMode, UntitledName};

/// Line endings for a new document: those of the system the app runs on,
/// CR LF on Windows and LF everywhere else. `platform` is the system's name as
/// the browser reports it ("Windows", "Win32", "macOS", "Linux x86_64", ...).
pub fn default_eol_mode(platform: &str) -> EolMode {
    let is_windows = platform.get(..3).is_some_and(|start| start.eq_ignore_ascii_case("win"));
    if is_windows {
        EolMode::Windows
    } else {
        EolMode::Unix
    }
}

/// Name for a new, never saved document: "new N" with the smallest N that no
/// open untitled document uses, as Notepad++ does.
pub fn untitled_name(used_numbers: &[u32]) -> UntitledName {
    let number = (1..).find(|candidate| !used_numbers.contains(candidate)).unwrap_or(1);
    UntitledName { number, title: format!("new {number}") }
}

/// Tab indexes a "close several documents" command closes, highest first so
/// they can be removed in that order without shifting the ones still to go.
/// `modified` holds one flag per tab.
pub fn tabs_to_close(scope: CloseScope, active: usize, modified: &[bool]) -> Vec<usize> {
    let wanted = |index: usize| match scope {
        CloseScope::All => true,
        CloseScope::AllButActive => index != active,
        CloseScope::ToLeft => index < active,
        CloseScope::ToRight => index > active,
        CloseScope::Unchanged => !modified[index],
        _ => false,
    };
    (0..modified.len()).rev().filter(|index| wanted(*index)).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn new_documents_get_the_line_endings_of_the_system() {
        for windows in ["Windows", "Win32", "Win64", "windows", "winnt"] {
            assert_eq!(default_eol_mode(windows), EolMode::Windows, "{windows}");
        }
        // "darwin" holds "win" without being Windows.
        for other in ["macOS", "MacIntel", "Linux", "Linux x86_64", "Android", "Chrome OS", "iPhone", "darwin", "", "wi", "æøå"] {
            assert_eq!(default_eol_mode(other), EolMode::Unix, "{other}");
        }
    }

    #[test]
    fn first_untitled_document_is_new_1() {
        let name = untitled_name(&[]);
        assert_eq!((name.number, name.title.as_str()), (1, "new 1"));
    }

    #[test]
    fn untitled_numbers_fill_gaps_first() {
        assert_eq!(untitled_name(&[1, 2, 3]).title, "new 4");
        assert_eq!(untitled_name(&[1, 3]).title, "new 2");
        assert_eq!(untitled_name(&[2, 5]).title, "new 1");
    }

    #[test]
    fn close_scopes() {
        let modified = [false, true, false, false, true];
        assert_eq!(tabs_to_close(CloseScope::All, 2, &modified), [4, 3, 2, 1, 0]);
        assert_eq!(tabs_to_close(CloseScope::AllButActive, 2, &modified), [4, 3, 1, 0]);
        assert_eq!(tabs_to_close(CloseScope::ToLeft, 2, &modified), [1, 0]);
        assert_eq!(tabs_to_close(CloseScope::ToRight, 2, &modified), [4, 3]);
        assert_eq!(tabs_to_close(CloseScope::Unchanged, 2, &modified), [3, 2, 0]);
    }

    #[test]
    fn nothing_to_close_at_the_edges() {
        let modified = [false, false];
        assert!(tabs_to_close(CloseScope::ToLeft, 0, &modified).is_empty());
        assert!(tabs_to_close(CloseScope::ToRight, 1, &modified).is_empty());
    }
}
