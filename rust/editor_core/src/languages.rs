//! Languages with syntax highlighting.
//!
//! The keywords, colours and file extensions are Notepad++'s own
//! (`language_data.rs`, generated from its sources). A language is identified
//! by the Language menu command that selects it; "None (Normal Text)" stands
//! for a document without a language.

use crate::ffi::{CommentSymbols, KeywordList, LanguageSetup, LexerProperty, TextStyle};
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
    /// The characters that make up a word, where the language has its own
    /// idea of that; otherwise empty.
    pub word_chars: &'static str,
    /// What starts a comment that runs to the end of the line, and what
    /// starts and ends one that can stop anywhere; empty where the language
    /// has no such comment.
    pub comment_line: &'static str,
    pub comment_start: &'static str,
    pub comment_end: &'static str,
    pub styles: &'static [StyleDef],
}

pub struct StyleDef {
    /// The lexer's number for this kind of text.
    pub id: u8,
    /// 0xRRGGBB, or `None` for the default colour.
    pub foreground: Option<u32>,
    pub background: Option<u32>,
    pub bold: bool,
    pub italic: bool,
    pub underline: bool,
    /// The background colour runs on to the edge of the window after the end
    /// of a line.
    pub eol_filled: bool,
    /// Text of this kind is not shown.
    pub hidden: bool,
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

/// File names that tell the language where the extension does not, as in
/// Notepad++ (`Buffer::setFileName`).
const FILE_NAMES: &[(&str, u32)] = &[
    ("makefile", id::IDM_LANG_MAKEFILE),
    ("GNUmakefile", id::IDM_LANG_MAKEFILE),
    ("CMakeLists.txt", id::IDM_LANG_CMAKE),
    ("SConstruct", id::IDM_LANG_PYTHON),
    ("SConscript", id::IDM_LANG_PYTHON),
    ("wscript", id::IDM_LANG_PYTHON),
    ("Rakefile", id::IDM_LANG_RUBY),
    ("Vagrantfile", id::IDM_LANG_RUBY),
    ("crontab", id::IDM_LANG_BASH),
    ("PKGBUILD", id::IDM_LANG_BASH),
    ("APKBUILD", id::IDM_LANG_BASH),
];

/// The language a file name stands for: by its extension, then by the name
/// itself, as Notepad++ does; `NORMAL_TEXT` when neither says anything.
pub fn language_for_file(name: &str) -> u32 {
    let by_extension = name.rsplit_once('.').and_then(|(_, extension)| {
        LANGUAGES.iter().find(|language| language.extensions.iter().any(|known| known.eq_ignore_ascii_case(extension)))
    });
    let by_name = || FILE_NAMES.iter().find(|(known, _)| known.eq_ignore_ascii_case(name)).and_then(|(_, command)| find(*command));
    by_extension.or_else(by_name).map_or(NORMAL_TEXT, |language| language.command)
}

/// Whether the command stands for a language that can be chosen.
pub fn is_language(command: u32) -> bool {
    find(command).is_some()
}

/// What Edit > Comment/Uncomment works with in a language. Normal text, and a
/// language without comments, has none of the symbols.
pub fn language_comments(command: u32) -> CommentSymbols {
    let language = find(command);
    let name = language.map_or("", |language| language.name);
    // Two languages have rules of their own in Notepad++: Baan C comments
    // start at the line's first column, without a space after the symbol, and
    // on empty lines too; Fortran 77's start at the first column.
    let baan = name == "baanc";
    CommentSymbols {
        line: language.map_or("", |language| language.comment_line).to_owned(),
        start: language.map_or("", |language| language.comment_start).to_owned(),
        end: language.map_or("", |language| language.comment_end).to_owned(),
        space_after_line_symbol: !baan,
        at_line_start: baan || name == "fortran77",
        empty_lines_too: baan,
    }
}

/// What the status bar calls a document in this language.
pub fn language_description(command: u32) -> String {
    find(command).map_or(NORMAL_TEXT_DESCRIPTION, |language| language.description).to_owned()
}

/// Everything the editing component needs to highlight a language. For normal
/// text, and for a command that is not a language, the lexer name is empty.
pub fn language_setup(command: u32) -> LanguageSetup {
    let Some(language) = find(command) else {
        return LanguageSetup {
            lexer: String::new(),
            keywords: Vec::new(),
            properties: Vec::new(),
            word_chars: String::new(),
            styles: Vec::new(),
        };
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
        word_chars: language.word_chars.to_owned(),
        styles: language
            .styles
            .iter()
            .map(|style| TextStyle {
                id: style.id,
                has_foreground: style.foreground.is_some(),
                foreground: style.foreground.map_or(0, scintilla_colour),
                has_background: style.background.is_some(),
                background: style.background.map_or(0, scintilla_colour),
                bold: style.bold,
                italic: style.italic,
                underline: style.underline,
                eol_filled: style.eol_filled,
                hidden: style.hidden,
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
        for name in ["notes.txt", "sql", "new 1", "query.sql.bak", "trailing.", "", "æøå.sqlx", "readme.md"] {
            assert_eq!(language_for_file(name), NORMAL_TEXT, "{name}");
        }
    }

    #[test]
    fn extensions_of_common_languages() {
        for (name, command) in [
            ("main.c", id::IDM_LANG_C),
            ("main.cpp", id::IDM_LANG_CPP),
            ("widget.H", id::IDM_LANG_CPP),
            ("Program.cs", id::IDM_LANG_CS),
            ("Main.java", id::IDM_LANG_JAVA),
            ("app.js", id::IDM_LANG_JS),
            ("app.ts", id::IDM_LANG_TYPESCRIPT),
            ("data.json", id::IDM_LANG_JSON),
            ("index.html", id::IDM_LANG_HTML),
            ("index.php", id::IDM_LANG_PHP),
            ("layout.xml", id::IDM_LANG_XML),
            ("style.css", id::IDM_LANG_CSS),
            ("script.py", id::IDM_LANG_PYTHON),
            ("lib.rs", id::IDM_LANG_RUST),
            ("main.go", id::IDM_LANG_GOLANG),
            ("run.sh", id::IDM_LANG_BASH),
            ("build.bat", id::IDM_LANG_BATCH),
            ("deploy.ps1", id::IDM_LANG_POWERSHELL),
            ("config.yml", id::IDM_LANG_YAML),
            ("settings.ini", id::IDM_LANG_INI),
            ("Cargo.toml", id::IDM_LANG_TOML),
            // Two languages claim .tex; the first in Notepad++'s list gets it.
            ("paper.tex", id::IDM_LANG_LATEX),
        ] {
            assert_eq!(language_for_file(name), command, "{name}");
        }
    }

    #[test]
    fn some_file_names_tell_the_language_by_themselves() {
        assert_eq!(language_for_file("Makefile"), id::IDM_LANG_MAKEFILE);
        assert_eq!(language_for_file("GNUmakefile"), id::IDM_LANG_MAKEFILE);
        assert_eq!(language_for_file("CMakeLists.txt"), id::IDM_LANG_CMAKE);
        assert_eq!(language_for_file("Vagrantfile"), id::IDM_LANG_RUBY);
        assert_eq!(language_for_file("PKGBUILD"), id::IDM_LANG_BASH);
        assert_eq!(language_for_file("Makefile.txt"), NORMAL_TEXT);
    }

    #[test]
    fn every_language_is_complete_and_consistent() {
        let mut commands = std::collections::HashSet::new();
        for language in LANGUAGES {
            let name = language.name;
            assert!(commands.insert(language.command), "{name}: command used twice");
            assert_ne!(language.command, NORMAL_TEXT, "{name}");
            assert!(!language.lexer.is_empty() && !language.description.is_empty(), "{name}");
            assert!(!language.extensions.is_empty(), "{name}: no file extension");
            assert!(!language.styles.is_empty(), "{name}: no styles");

            let mut lists = std::collections::HashSet::new();
            for (index, words) in language.keyword_lists {
                // Lexilla lexers take at most nine keyword lists.
                assert!(*index <= 8 && lists.insert(*index), "{name}: keyword list {index}");
                assert!(!words.is_empty() && !words.contains("  ") && *words == words.trim(), "{name}: keyword list {index}");
            }
            let mut styles = std::collections::HashSet::new();
            assert!(language.styles.iter().all(|style| styles.insert(style.id)), "{name}: style listed twice");
        }
        assert!(LANGUAGES.len() >= 90, "{} languages", LANGUAGES.len());
        assert!(!is_language(id::IDM_LANG_OBJC) && !is_language(NORMAL_TEXT));
    }

    #[test]
    fn c_like_languages_share_the_cpp_lexer() {
        let cpp = language_setup(id::IDM_LANG_CPP);
        assert_eq!(cpp.lexer, "cpp");
        let words = |index: u8| cpp.keywords.iter().find(|list| list.index == index).map_or("", |list| list.words.as_str());
        assert!(words(0).split(' ').any(|word| word == "return"));
        assert!(words(1).split(' ').any(|word| word == "int"));
        // Doxygen keywords, shared by the whole family.
        assert!(words(2).split(' ').any(|word| word == "param"));
        assert!(cpp.properties.iter().any(|property| property.name == "lexer.cpp.track.preprocessor" && property.value == "0"));
        for command in [id::IDM_LANG_C, id::IDM_LANG_CS, id::IDM_LANG_JAVA, id::IDM_LANG_JS, id::IDM_LANG_TYPESCRIPT, id::IDM_LANG_GOLANG] {
            assert_eq!(language_setup(command).lexer, "cpp");
        }
    }

    #[test]
    fn html_carries_the_languages_embedded_in_it() {
        let html = language_setup(id::IDM_LANG_HTML);
        assert_eq!(html.lexer, "hypertext");
        let words = |index: u8| html.keywords.iter().find(|list| list.index == index).map_or("", |list| list.words.as_str());
        assert!(words(0).split(' ').any(|word| word == "div"), "HTML tags");
        assert!(words(1).split(' ').any(|word| word == "function"), "JavaScript");
        assert!(words(4).split(' ').any(|word| word == "echo"), "PHP");
        // Script blocks are tinted to the edge of the window.
        assert!(html.styles.iter().any(|style| style.eol_filled));
        assert_eq!(language_setup(id::IDM_LANG_PHP).lexer, "hypertext");
        assert_eq!(language_setup(id::IDM_LANG_XML).lexer, "xml");
    }

    #[test]
    fn comment_symbols_of_languages() {
        let symbols = |command: u32| {
            let comments = language_comments(command);
            (comments.line, comments.start, comments.end)
        };
        let owned = |line: &str, start: &str, end: &str| (line.to_owned(), start.to_owned(), end.to_owned());
        assert_eq!(symbols(id::IDM_LANG_CPP), owned("//", "/*", "*/"));
        assert_eq!(symbols(id::IDM_LANG_SQL), owned("--", "/*", "*/"));
        assert_eq!(symbols(id::IDM_LANG_PYTHON), owned("#", "", ""));
        assert_eq!(symbols(id::IDM_LANG_HTML), owned("", "<!--", "-->"));
        assert_eq!(symbols(id::IDM_LANG_BATCH), owned("REM", "", ""));
        assert_eq!(symbols(NORMAL_TEXT), owned("", "", ""));

        let usual = language_comments(id::IDM_LANG_CPP);
        assert!(usual.space_after_line_symbol && !usual.at_line_start && !usual.empty_lines_too);
        let baan = language_comments(id::IDM_LANG_BAANC);
        assert!(!baan.space_after_line_symbol && baan.at_line_start && baan.empty_lines_too);
        let fortran = language_comments(id::IDM_LANG_FORTRAN_77);
        assert!(fortran.space_after_line_symbol && fortran.at_line_start && !fortran.empty_lines_too);
    }

    #[test]
    fn languages_with_their_own_word_characters() {
        assert!(language_setup(id::IDM_LANG_RUST).word_chars.ends_with("_#"));
        assert!(language_setup(id::IDM_LANG_SQL).word_chars.is_empty());
    }

    #[test]
    fn descriptions_are_notepad_plus_plus_wording() {
        assert_eq!(language_description(id::IDM_LANG_SQL), "Structured Query Language file");
        assert_eq!(language_description(NORMAL_TEXT), "Normal text file");
        assert_eq!(language_description(id::IDM_LANG_CPP), "C++ source file");
        assert_eq!(language_description(id::IDM_LANG_PYTHON), "Python file");
        // A language that is not offered reads as normal text.
        assert_eq!(language_description(id::IDM_LANG_OBJC), "Normal text file");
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
