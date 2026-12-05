//! Languages with syntax highlighting.
//!
//! The keywords, colours and file extensions are Notepad++'s own
//! (`language_data.rs`, generated from its sources). A language is identified
//! by the Language menu command that selects it; "None (Normal Text)" stands
//! for a document without a language.

use crate::ffi::{KeywordList, LanguageSetup, LexerProperty, TextStyle};
use crate::language_data::{LANGUAGES, NORMAL_TEXT_DESCRIPTION};
use crate::menu_data::id;

pub struct LanguageDef {
    /// The Language menu command that selects the language.
    pub command: u32,
    /// Notepad++'s name for the language.
    #[allow(dead_code)]
    pub name: &'static str,
    /// Name of the Lexilla lexer that highlights it.
    pub lexer: &'static str,
    /// What the status bar calls a document in this language.
    pub description: &'static str,
    /// File extensions, without the dot.
    pub extensions: &'static [&'static str],
    /// Words for the lexer's keyword lists, by list index.
    pub keyword_lists: &'static [(u8, &'static str)],
    pub properties: &'static [(&'static str, &'static str)],
    pub styles: &'static [StyleDef],
}

pub struct StyleDef {
    /// The lexer's number for this kind of text.
    pub id: u8,
    /// 0xRRGGBB.
    pub foreground: u32,
    pub background: u32,
    pub bold: bool,
    pub italic: bool,
    pub underline: bool,
}

/// The command for a document without a language.
pub const NORMAL_TEXT: u32 = id::IDM_LANG_TEXT;

fn find(command: u32) -> Option<&'static LanguageDef> {
    LANGUAGES.iter().find(|language| language.command == command)
}

/// The Language menu commands that work: normal text, then each language.
pub fn language_commands() -> Vec<u32> {
    std::iter::once(NORMAL_TEXT).chain(LANGUAGES.iter().map(|language| language.command)).collect()
}

/// The language a file name stands for, going by its extension as Notepad++
/// does; `NORMAL_TEXT` when the extension says nothing.
pub fn language_for_file(name: &str) -> u32 {
    let Some((_, extension)) = name.rsplit_once('.') else {
        return NORMAL_TEXT;
    };
    LANGUAGES
        .iter()
        .find(|language| language.extensions.iter().any(|known| known.eq_ignore_ascii_case(extension)))
        .map_or(NORMAL_TEXT, |language| language.command)
}

/// What the status bar calls a document in this language.
pub fn language_description(command: u32) -> String {
    find(command).map_or(NORMAL_TEXT_DESCRIPTION, |language| language.description).to_owned()
}

/// Everything the editing component needs to highlight a language. For normal
/// text, and for a command that is not a language, the lexer name is empty.
pub fn language_setup(command: u32) -> LanguageSetup {
    let Some(language) = find(command) else {
        return LanguageSetup { lexer: String::new(), keywords: Vec::new(), properties: Vec::new(), styles: Vec::new() };
    };
    LanguageSetup {
        lexer: language.lexer.to_owned(),
        keywords: language
            .keyword_lists
            .iter()
            .map(|(index, words)| KeywordList { index: *index, words: (*words).to_owned() })
            .collect(),
        properties: language
            .properties
            .iter()
            .map(|(name, value)| LexerProperty { name: (*name).to_owned(), value: (*value).to_owned() })
            .collect(),
        styles: language
            .styles
            .iter()
            .map(|style| TextStyle {
                id: style.id,
                foreground: scintilla_colour(style.foreground),
                background: scintilla_colour(style.background),
                bold: style.bold,
                italic: style.italic,
                underline: style.underline,
            })
            .collect(),
    }
}

/// 0xRRGGBB to the 0xBBGGRR the editing component takes.
fn scintilla_colour(rgb: u32) -> u32 {
    ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn normal_text_comes_first_among_the_language_commands() {
        let commands = language_commands();
        assert_eq!(commands[0], id::IDM_LANG_TEXT);
        assert!(commands.contains(&id::IDM_LANG_SQL));
    }

    #[test]
    fn a_file_extension_tells_the_language() {
        assert_eq!(language_for_file("query.sql"), id::IDM_LANG_SQL);
        assert_eq!(language_for_file("QUERY.SQL"), id::IDM_LANG_SQL);
        assert_eq!(language_for_file("backup.2026.sql"), id::IDM_LANG_SQL);
        assert_eq!(language_for_file(".sql"), id::IDM_LANG_SQL);
    }

    #[test]
    fn other_file_names_are_normal_text() {
        for name in ["notes.txt", "sql", "new 1", "query.sql.bak", "trailing.", "", "æøå.sqlx"] {
            assert_eq!(language_for_file(name), NORMAL_TEXT, "{name}");
        }
    }

    #[test]
    fn descriptions_are_notepad_plus_plus_wording() {
        assert_eq!(language_description(id::IDM_LANG_SQL), "Structured Query Language file");
        assert_eq!(language_description(NORMAL_TEXT), "Normal text file");
        // A language that is not built yet reads as normal text.
        assert_eq!(language_description(id::IDM_LANG_C), "Normal text file");
    }

    #[test]
    fn sql_setup_has_lexer_keywords_and_colours() {
        let setup = language_setup(id::IDM_LANG_SQL);
        assert_eq!(setup.lexer, "sql");

        let keywords = setup.keywords.iter().find(|list| list.index == 0).expect("main keyword list");
        let words: Vec<&str> = keywords.words.split(' ').collect();
        for word in ["select", "from", "where", "insert", "update", "delete"] {
            assert!(words.contains(&word), "{word}");
        }
        // The lexer compares lower-cased words, so the lists must be lower case.
        assert!(setup.keywords.iter().all(|list| list.words == list.words.to_lowercase()));
        let types = setup.keywords.iter().find(|list| list.index == 4).expect("data types");
        assert!(types.words.split(' ').any(|word| word == "varchar"));

        assert!(setup.properties.iter().any(|property| property.name == "sql.backslash.escapes" && property.value == "0"));

        // Keywords are bold blue, comments green: blue is 0xFF0000 as the editing component counts.
        let keyword = setup.styles.iter().find(|style| style.id == 5).expect("keyword style");
        assert_eq!((keyword.foreground, keyword.background, keyword.bold), (0xFF0000, 0xFFFFFF, true));
        let comment = setup.styles.iter().find(|style| style.id == 2).expect("line comment style");
        assert_eq!((comment.foreground, comment.bold), (0x008000, false));
    }

    #[test]
    fn normal_text_has_no_lexer() {
        let setup = language_setup(NORMAL_TEXT);
        assert!(setup.lexer.is_empty() && setup.keywords.is_empty() && setup.styles.is_empty());
    }

    #[test]
    fn colours_swap_red_and_blue() {
        assert_eq!(scintilla_colour(0xFF8000), 0x0080FF);
        assert_eq!(scintilla_colour(0x123456), 0x563412);
    }
}
