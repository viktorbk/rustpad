//! The text a visit starts with: what the app is, where it comes from and how
//! to use it. It is the content of the first document, so it has the line
//! endings a new document gets.

use crate::ffi::EolMode;

const TEXT: &str = include_str!("welcome.txt");

/// The welcome text with the given line endings. The last line has none, so
/// the document has as many lines as the text.
pub fn welcome_text(eol: EolMode) -> String {
    let ending = match eol {
        EolMode::Windows => "\r\n",
        EolMode::Macintosh => "\r",
        _ => "\n",
    };
    TEXT.lines().collect::<Vec<_>>().join(ending)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_text_is_forty_lines_that_fit_a_small_window() {
        let lines: Vec<&str> = TEXT.lines().collect();
        assert_eq!(lines.len(), 40);
        for line in &lines {
            assert!(line.chars().count() <= 78, "too long: {line}");
            assert!(line.is_ascii() && *line == line.trim_end(), "{line:?}");
        }
    }

    #[test]
    fn it_names_the_app_and_thanks_notepad_plus_plus() {
        assert!(TEXT.starts_with(&format!("Welcome to {}\n", crate::APP_NAME)));
        assert!(TEXT.contains("inspired by Notepad++"));
        assert!(TEXT.contains("Thank you"));
        assert!(TEXT.contains("not part of Notepad++"));
    }

    #[test]
    fn the_number_of_languages_it_gives_is_the_language_menu_s() {
        // The Language menu also has "None (Normal Text)", which is not a language.
        let languages = crate::languages::language_commands().len() - 1;
        assert!(TEXT.contains(&format!("colours for {languages} languages")), "{languages}");
    }

    #[test]
    fn the_shortcuts_it_names_are_the_menu_s() {
        let menu = crate::commands::menu_entries();
        let shortcut = |id: u32| menu.iter().find(|entry| entry.id == id).expect("in the menu").shortcut.clone();
        use crate::menu_data::id;
        for command in [
            id::IDM_FILE_NEW,
            id::IDM_FILE_OPEN,
            id::IDM_FILE_SAVE,
            id::IDM_FILE_CLOSE,
            id::IDM_EDIT_BLOCK_COMMENT,
            id::IDM_VIEW_TAB_NEXT,
            id::IDM_MACRO_PLAYBACKRECORDEDMACRO,
        ] {
            let keys = shortcut(command);
            assert!(!keys.is_empty() && TEXT.contains(&keys), "{command}: {keys:?}");
        }
    }

    #[test]
    fn it_gets_the_line_endings_asked_for_and_none_at_the_end() {
        let windows = welcome_text(EolMode::Windows);
        assert_eq!(windows.matches("\r\n").count(), 39);
        assert_eq!(windows.replace("\r\n", "").matches(['\r', '\n']).count(), 0);
        let unix = welcome_text(EolMode::Unix);
        assert_eq!(unix.matches('\n').count(), 39);
        assert!(!unix.contains('\r') && !unix.ends_with('\n'));
        assert_eq!(welcome_text(EolMode::Macintosh).matches('\r').count(), 39);
    }
}
