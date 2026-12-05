//! Guessing the language of text that comes without a file name, such as text
//! pasted into a new document.
//!
//! Notepad++ has nothing like this for SQL, so the rules are this app's own.
//! They look for whole statements ("select ... from name", "insert into
//! name", "create table name (") at the start of a line and stay away from
//! text that reads like prose or like another programming language. A wrong
//! guess only costs some colour, and Language > None takes it away again.

use crate::languages::{NORMAL_TEXT, is_language};
use crate::menu_data::id;

/// Only the start of a long text is looked at.
const SAMPLE_BYTES: usize = 64 * 1024;

/// Points a text needs to count as SQL. One unmistakable statement is worth
/// this much; weaker signs (a `where` clause, `order by`, a line ending in
/// `;`) are worth one point each.
const SQL_THRESHOLD: u32 = 4;
const CLEAR: u32 = SQL_THRESHOLD;

/// The language of the text, or `NORMAL_TEXT` unless the signs are clear.
pub fn detect_language(text: &[u8]) -> u32 {
    let by_first_line = language_from_first_line(text);
    if by_first_line != NORMAL_TEXT {
        return by_first_line;
    }
    let sample = &text[..text.len().min(SAMPLE_BYTES)];
    let lowered = String::from_utf8_lossy(sample).to_ascii_lowercase();
    if sql_score(&lowered) >= SQL_THRESHOLD {
        id::IDM_LANG_SQL
    } else {
        NORMAL_TEXT
    }
}

/// How far into the first line to look; a `#!` line can hold a long path.
const FIRST_LINE_BYTES: usize = 256;

/// Interpreters a `#!` line can name, by the start of the program's name
/// ("python3.12" is Python). Any other name ending in "sh" is a shell.
const INTERPRETERS: &[(&str, u32)] = &[
    ("python", id::IDM_LANG_PYTHON),
    ("perl", id::IDM_LANG_PERL),
    ("php", id::IDM_LANG_PHP),
    ("ruby", id::IDM_LANG_RUBY),
    ("node", id::IDM_LANG_JS),
];

/// Ways a file can start, in the order Notepad++ tries them: `<?` alone has to
/// come after the two longer ones.
const FIRST_LINE_LANGUAGES: &[(&str, u32)] = &[
    ("<?xml", id::IDM_LANG_XML),
    ("<?php", id::IDM_LANG_PHP),
    ("<html", id::IDM_LANG_HTML),
    ("<!DOCTYPE html", id::IDM_LANG_HTML),
    ("<?", id::IDM_LANG_PHP),
];

/// The language of a file whose name does not tell it, going by its first
/// line: a `#!` line naming an interpreter, or the way an XML, HTML or PHP
/// file starts. These are the cases Notepad++ knows
/// (`FileManager::detectLanguageFromTextBeginning`), read more carefully:
/// Notepad++ looks for "sh", "python", ... anywhere in the `#!` line, which
/// calls `#!/usr/share/tool/python3` a shell script, and it wants
/// `<!DOCTYPE html` in exactly that case, which misses the usual
/// `<!doctype html>`.
pub fn language_from_first_line(text: &[u8]) -> u32 {
    let text = text.strip_prefix(&[0xEF, 0xBB, 0xBF]).unwrap_or(text);
    let start = text.iter().position(|byte| !matches!(byte, b' ' | b'\t' | b'\r' | b'\n')).unwrap_or(text.len());
    let line = &text[start..text.len().min(start + FIRST_LINE_BYTES)];
    let line = &line[..line.iter().position(|byte| matches!(byte, b'\r' | b'\n')).unwrap_or(line.len())];

    let found = if let Some(command_line) = line.strip_prefix(b"#!") {
        interpreter_language(&String::from_utf8_lossy(command_line))
    } else {
        FIRST_LINE_LANGUAGES
            .iter()
            .find(|(beginning, _)| line.get(..beginning.len()).is_some_and(|start| start.eq_ignore_ascii_case(beginning.as_bytes())))
            .map(|(_, command)| *command)
    };
    found.filter(|command| is_language(*command)).unwrap_or(NORMAL_TEXT)
}

/// The language of the program a `#!` line runs: the program itself, or the
/// one `env` is asked to find ("/usr/bin/env -S python3 -u").
fn interpreter_language(command_line: &str) -> Option<u32> {
    let name_of = |path: &str| path.rsplit(['/', '\\']).next().unwrap_or("").to_ascii_lowercase();
    let mut words = command_line.split_ascii_whitespace();
    let mut program = name_of(words.next()?);
    if program == "env" {
        // Options and variable assignments come before the program's name.
        program = name_of(words.find(|word| !word.starts_with('-') && !word.contains('='))?);
    }
    INTERPRETERS
        .iter()
        .find(|(interpreter, _)| program.starts_with(interpreter))
        .map(|(_, command)| *command)
        .or_else(|| program.ends_with("sh").then_some(id::IDM_LANG_BASH))
}

#[derive(Clone, Copy, Debug)]
struct Token<'a> {
    text: &'a str,
    /// First on its line.
    line_start: bool,
    /// Last on its line.
    line_end: bool,
}

/// Stands for a string literal; what is inside does not matter.
const STRING: &str = "''";
/// A full stop followed by a space or the end of a line, as at the end of a
/// sentence. In SQL a dot sits tight between two names.
const SENTENCE_END: &str = ". ";

struct Tokens<'a> {
    list: Vec<Token<'a>>,
    /// A line that starts with `--`.
    line_comment: bool,
    /// Whether the line being read has a token yet.
    line_open: bool,
}

impl<'a> Tokens<'a> {
    fn push(&mut self, text: &'a str) {
        self.list.push(Token { text, line_start: !self.line_open, line_end: false });
        self.line_open = true;
    }

    fn end_line(&mut self) {
        if self.line_open {
            if let Some(last) = self.list.last_mut() {
                last.line_end = true;
            }
        }
        self.line_open = false;
    }
}

/// Splits lower-cased text into words and single symbols, leaving out SQL
/// comments and the content of strings.
fn tokenize(text: &str) -> Tokens<'_> {
    let bytes = text.as_bytes();
    // Bytes of other alphabets count as letters, which also keeps every
    // slice on a character boundary.
    let is_word = |byte: u8| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'@' | b'#' | b'$') || byte >= 0x80;

    let mut tokens = Tokens { list: Vec::new(), line_comment: false, line_open: false };

    let mut at = 0;
    while at < bytes.len() {
        let byte = bytes[at];
        let next = bytes.get(at + 1).copied();
        match byte {
            b'\n' => {
                tokens.end_line();
                at += 1;
            }
            _ if byte.is_ascii_whitespace() => at += 1,
            b'-' if next == Some(b'-') => {
                tokens.line_comment |= !tokens.line_open;
                while at < bytes.len() && bytes[at] != b'\n' {
                    at += 1;
                }
            }
            b'/' if next == Some(b'*') => {
                let end = text[at + 2..].find("*/").map_or(bytes.len(), |found| at + 2 + found + 2);
                if text[at..end].contains('\n') {
                    tokens.end_line();
                }
                at = end;
            }
            b'\'' => {
                at += 1;
                // A doubled quote inside a string is a quote character.
                while at < bytes.len() {
                    if bytes[at] == b'\'' {
                        if bytes.get(at + 1) == Some(&b'\'') {
                            at += 1;
                        } else {
                            break;
                        }
                    }
                    at += 1;
                }
                at += 1;
                tokens.push(STRING);
            }
            b'.' if next.is_none_or(|after| after.is_ascii_whitespace()) => {
                tokens.push(SENTENCE_END);
                at += 1;
            }
            _ if is_word(byte) => {
                let start = at;
                while at < bytes.len() && is_word(bytes[at]) {
                    at += 1;
                }
                tokens.push(&text[start..at]);
            }
            _ => {
                tokens.push(&text[at..at + 1]);
                at += 1;
            }
        }
    }
    tokens.end_line();
    tokens
}

/// Words that give prose away when they turn up inside a would-be statement.
const PROSE_WORDS: &[&str] = &["the", "you", "your", "please"];

/// Words that cannot be the name of a table or another object here: prose
/// words and SQL's own.
const NOT_A_NAME: &[&str] = &[
    "the", "you", "your", "please", "a", "an", "of", "on", "for", "in", "to", "and", "or", "is", "it", "this", "that",
    "as", "by", "with", "from", "where", "set", "values", "select", "table", "into",
];

/// Words another programming language starts its lines with and SQL does not.
const OTHER_LANGUAGE_LINE_STARTS: &[&str] = &[
    "def", "class", "import", "function", "var", "let", "const", "public", "private", "protected", "namespace",
    "#include", "<",
];

const OBJECT_KINDS: &[&str] = &[
    "table", "view", "index", "procedure", "proc", "function", "trigger", "schema", "database", "sequence", "type",
    "user", "role", "login",
];
const CREATE_MODIFIERS: &[&str] = &[
    "or", "replace", "alter", "unique", "clustered", "nonclustered", "temporary", "temp", "global", "materialized",
    "external",
];
const ALTER_TABLE_ACTIONS: &[&str] = &[
    "add", "drop", "alter", "modify", "rename", "with", "check", "nocheck", "enable", "disable", "switch", "set",
];
const COMPARISONS: &[&str] = &["=", "<", ">", "!", "like", "in", "is", "between", "not"];
const SESSION_SETTINGS: &[&str] = &["nocount", "xact_abort", "ansi_nulls", "quoted_identifier", "identity_insert", "transaction"];
const PRIVILEGES: &[&str] = &["select", "insert", "update", "delete", "execute", "all", "usage", "connect"];

fn is_name(word: &str) -> bool {
    let starts_like_one = word.chars().next().is_some_and(|first| first.is_alphabetic() || matches!(first, '_' | '@' | '#' | '[' | '"'));
    starts_like_one && !NOT_A_NAME.contains(&word)
}

struct Scan<'a> {
    tokens: &'a [Token<'a>],
}

impl<'a> Scan<'a> {
    fn word(&self, index: usize) -> &'a str {
        self.tokens.get(index).map_or("", |token| token.text)
    }

    fn starts_statement(&self, index: usize) -> bool {
        self.tokens[index].line_start || index == 0 || matches!(self.word(index - 1), ";" | "(")
    }

    fn ends_line(&self, index: usize) -> bool {
        self.tokens.get(index).is_none_or(|token| token.line_end)
    }

    /// Index after the statement that holds `index`: its `;` or the end.
    fn statement_end(&self, index: usize) -> usize {
        (index..self.tokens.len()).find(|at| self.word(*at) == ";").unwrap_or(self.tokens.len())
    }

    fn find(&self, range: std::ops::Range<usize>, wanted: &str) -> Option<usize> {
        range.take_while(|at| *at < self.tokens.len()).find(|at| self.word(*at) == wanted)
    }

    fn reads_like_prose(&self, range: std::ops::Range<usize>) -> bool {
        range.take_while(|at| *at < self.tokens.len()).any(|at| PROSE_WORDS.contains(&self.word(at)) || self.word(at) == SENTENCE_END)
    }

    /// Index of the name in "kind [if [not] exists] name".
    fn name_after(&self, mut index: usize) -> Option<usize> {
        if self.word(index) == "if" {
            index += if self.word(index + 1) == "not" { 3 } else { 2 };
        }
        is_name(self.word(index)).then_some(index)
    }

    /// Points for the statement that starts at `index`.
    fn statement(&self, index: usize) -> u32 {
        let word = |offset: usize| self.word(index + offset);
        match word(0) {
            "select" => {
                let end = self.statement_end(index).min(index + 400);
                let from = self.find(index + 1..end, "from");
                let named = from.is_some_and(|from| is_name(self.word(from + 1)) || self.word(from + 1) == "(");
                if named && !self.reads_like_prose(index..end) { CLEAR } else { 0 }
            }
            "insert" if word(1) == "into" && is_name(word(2)) => CLEAR,
            "update" if is_name(word(1)) => {
                let set = self.find(index + 2..index + 8, "set");
                let assigns = set.is_some_and(|set| is_name(self.word(set + 1)) && self.find(set + 2..set + 6, "=").is_some());
                if assigns && !self.reads_like_prose(index..index + 8) { CLEAR } else { 0 }
            }
            "delete" if word(1) == "from" && is_name(word(2)) && !self.reads_like_prose(index..index + 8) => CLEAR,
            "truncate" if word(1) == "table" && is_name(word(2)) => CLEAR,
            "create" | "alter" | "drop" => self.definition(index),
            "merge" if word(1) == "into" || self.find(index + 2..index + 8, "using").is_some() => CLEAR,
            "begin" | "commit" | "rollback" | "save" if matches!(word(1), "transaction" | "tran" | "work") => CLEAR,
            "commit" | "rollback" if word(1) == ";" || self.ends_line(index) => 2,
            "begin" if word(1) == "try" => 3,
            "declare" if word(1).starts_with('@') => CLEAR,
            "grant" | "revoke" if PRIVILEGES.contains(&word(1)) => CLEAR,
            "set" if SESSION_SETTINGS.contains(&word(1)) => 3,
            "set" if word(1).starts_with('@') => 2,
            "with" if is_name(word(1)) && word(2) == "as" && word(3) == "(" => 3,
            "union" if word(1) == "select" || (word(1) == "all" && word(2) == "select") => 2,
            "exec" | "execute" if is_name(word(1)) => 2,
            "use" if is_name(word(1)) && (word(2) == ";" || self.ends_line(index + 1)) => 2,
            "go" if self.ends_line(index) => 2,
            "if" if word(1) == "exists" || (word(1) == "not" && word(2) == "exists") || word(1).starts_with('@') => 2,
            _ => 0,
        }
    }

    /// Points for "create|alter|drop [modifiers] kind name ...".
    fn definition(&self, index: usize) -> u32 {
        let verb = self.word(index);
        let mut kind = index + 1;
        while CREATE_MODIFIERS.contains(&self.word(kind)) && kind < index + 5 {
            kind += 1;
        }
        if !OBJECT_KINDS.contains(&self.word(kind)) {
            return 0;
        }
        let Some(name) = self.name_after(kind + 1) else {
            return 0;
        };
        // The name may be qualified ("dbo.orders"), so what follows it is looked
        // for a few tokens on.
        let follows = |wanted: &[&str]| (name + 1..name + 8).any(|at| wanted.contains(&self.word(at)));
        let confirmed = match (verb, self.word(kind)) {
            ("create", "table") => follows(&["(", "as"]),
            ("create", _) => follows(&["(", "as", "on", ";", "returns", "authorization"]) || self.ends_line(name),
            ("alter", "table") => follows(ALTER_TABLE_ACTIONS),
            ("alter", _) => follows(&["(", "as", "on", ";", "rebuild", "set", "add"]),
            _ => self.word(name + 1) == ";" || self.ends_line(name) || self.word(name + 1) == ".",
        };
        if confirmed { CLEAR } else { 2 }
    }
}

fn sql_score(lowered: &str) -> u32 {
    let tokens = tokenize(lowered);
    let scan = Scan { tokens: &tokens.list };

    // Braces and these line starts belong to other languages, where SQL often
    // sits inside strings.
    let foreign = tokens.list.iter().any(|token| {
        matches!(token.text, "{" | "}") || (token.line_start && OTHER_LANGUAGE_LINE_STARTS.contains(&token.text))
    });
    if foreign {
        return 0;
    }

    let mut score = 0;
    // Weaker signs, each counted once.
    let (mut where_clause, mut grouping, mut ordering, mut join, mut terminator, mut variable) =
        (false, false, false, false, false, false);
    for index in 0..tokens.list.len() {
        if scan.starts_statement(index) {
            score += scan.statement(index);
        }
        match scan.word(index) {
            "where" | "and" | "having" if is_name(scan.word(index + 1)) => {
                where_clause |= (index + 2..index + 5).any(|at| COMPARISONS.contains(&scan.word(at)));
            }
            "group" if scan.word(index + 1) == "by" => grouping = true,
            "order" if scan.word(index + 1) == "by" => ordering = true,
            "join" if is_name(scan.word(index + 1)) => join |= scan.find(index + 2..index + 6, "on").is_some(),
            ";" if scan.ends_line(index) => terminator = true,
            word if word.starts_with('@') => variable = true,
            _ => {}
        }
    }
    let weaker = [where_clause, grouping, ordering, join, terminator, variable, tokens.line_comment];
    score + weaker.iter().filter(|seen| **seen).count() as u32
}

#[cfg(test)]
mod tests {
    use super::*;

    fn is_sql(text: &str) -> bool {
        detect_language(text.as_bytes()) == id::IDM_LANG_SQL
    }

    #[test]
    fn the_first_line_can_tell_the_language() {
        for (text, command) in [
            ("#!/bin/bash\necho hi", id::IDM_LANG_BASH),
            ("#!/usr/bin/env python3\nprint(1)", id::IDM_LANG_PYTHON),
            ("#!/usr/bin/perl -w", id::IDM_LANG_PERL),
            ("#!/usr/bin/env node\nconsole.log(1)", id::IDM_LANG_JS),
            ("#!/usr/bin/ruby", id::IDM_LANG_RUBY),
            ("<?xml version=\"1.0\"?>\n<a/>", id::IDM_LANG_XML),
            ("\n\n  <?xml version=\"1.0\"?>", id::IDM_LANG_XML),
            ("\u{FEFF}<?xml version=\"1.0\"?>", id::IDM_LANG_XML),
            ("<?php echo 1;", id::IDM_LANG_PHP),
            ("<? echo 1;", id::IDM_LANG_PHP),
            ("<html lang=\"en\">", id::IDM_LANG_HTML),
            ("<!DOCTYPE html>\n<html>", id::IDM_LANG_HTML),
            ("<!doctype html>\n<html>", id::IDM_LANG_HTML),
            ("<HTML>", id::IDM_LANG_HTML),
            // Every shell, and nothing that only has "sh" somewhere in its path.
            ("#!/bin/sh", id::IDM_LANG_BASH),
            ("#!/usr/bin/env zsh", id::IDM_LANG_BASH),
            ("#! /bin/dash -e", id::IDM_LANG_BASH),
            ("#!/usr/local/share/python3", id::IDM_LANG_PYTHON),
            ("#!/home/ash/venv/bin/python", id::IDM_LANG_PYTHON),
            ("#!/opt/shared/node", id::IDM_LANG_JS),
            ("#!/usr/bin/env -S python3.12 -u", id::IDM_LANG_PYTHON),
            ("#!/usr/bin/env LANG=C perl", id::IDM_LANG_PERL),
            ("#!/a/very/long/path/that/goes/on/and/on/before/it/gets/to/the/bin/ruby", id::IDM_LANG_RUBY),
        ] {
            assert_eq!(language_from_first_line(text.as_bytes()), command, "{text}");
            assert_eq!(detect_language(text.as_bytes()), command, "{text}");
        }
        for text in [
            "",
            "   ",
            "#!",
            "#!/usr/bin/awk -f",
            "#!/usr/share/tool",
            "#!/usr/bin/env",
            "# just a comment",
            "hello <?xml",
            "<div>",
            "<!doctype htm",
            "text\n#!/bin/bash",
        ] {
            assert_eq!(language_from_first_line(text.as_bytes()), NORMAL_TEXT, "{text}");
        }
    }

    #[test]
    fn single_statements_are_sql() {
        for text in [
            "select * from users",
            "SELECT name FROM users",
            "  select a.id, b.name from orders a join customers b on a.id = b.id",
            "SELECT TOP 10 * FROM dbo.Orders ORDER BY Created DESC;",
            "select count(*) from t where x is null",
            "select extract(year from d) from t",
            "select x from (select 1 as x) q",
            "insert into t (a, b) values (1, 'x')",
            "INSERT INTO t SELECT * FROM s",
            "update users set name = 'x' where id = 1",
            "UPDATE s\nSET s.Dato = k.NyDato\nFROM avdekl.Statuser s",
            "delete from users where id = 1",
            "create table t (id int primary key)",
            "CREATE TABLE IF NOT EXISTS dbo.t (\n  id int\n)",
            "create or replace view v as select 1",
            "CREATE UNIQUE INDEX ix ON t (a)",
            "alter table t add c int",
            "drop table users;",
            "DROP TABLE IF EXISTS users",
            "truncate table t",
            "BEGIN TRANSACTION;",
            "declare @n int = 3",
            "grant select on t to u",
            "merge into t using s on t.id = s.id",
            "with q as (select 1) select * from q",
        ] {
            assert!(is_sql(text), "{text}");
        }
    }

    #[test]
    fn a_script_with_comments_strings_and_variables_is_sql() {
        // Comments and strings hold prose, which must not count against it.
        let script = "-- The rows and their old and new date.\n\
                      SELECT s.Id AS StatusId,\n       s.DeklarasjonId\n\
                      INTO avdekl.Korreksjon\nFROM avdekl.Statuser s\n\
                      JOIN avdekl.Deklarasjoner d ON d.Id = s.DeklarasjonId\n\
                      WHERE s.IsDeleted = 0\n  AND s.Dato >= '2026-11-01';\n\n\
                      SET @antall = @@ROWCOUNT;\nIF @antall <> @forventet\n\
                      \x20   THROW 50002, 'The number of rows is not the expected one. Nothing is changed.', 1;\n";
        assert!(is_sql(script));
        assert!(is_sql("/* please note: the list you asked for */\nselect id from t"));
    }

    #[test]
    fn weaker_signs_add_up() {
        assert!(is_sql("where a = 1\ngroup by b\norder by c;\n-- done"));
        assert!(is_sql("commit;\nrollback;"));
        assert!(!is_sql("order by date"));
        assert!(!is_sql("commit"));
    }

    #[test]
    fn prose_is_not_sql() {
        for text in [
            "",
            "Hello world",
            "Select a file from the list.",
            "Select the text you want from the document and press Ctrl+C.",
            "1. Select File from the menu. Then click Open.",
            "Please select your country from the list",
            "Insert into the slot",
            "Update the settings",
            "Update your set of rules = fun",
            "Delete from the list any items you no longer need",
            "Create table of contents",
            "Create function prototypes for the module",
            "Use scissors",
            "Go",
            "Commit changes\nRollback plan",
            "Sorted in order by date, we group by name; that is all.",
            "Kjære Viktor,\nvelg en fil fra listen.\n",
            "name,age\nAnna,31\nOle,45\n",
            "It's the user's choice: don't select anything from here",
        ] {
            assert!(!is_sql(text), "{text}");
        }
    }

    #[test]
    fn other_programming_languages_are_not_sql() {
        for text in [
            "import os\nrows = db.execute('select * from users')\n",
            "var sql = \"SELECT * FROM users\";\n",
            "const q = `\nselect * from users\n`;",
            "function load() {\n  return query(\"select * from t\");\n}",
            "{ \"select\": \"* from t\" }",
            "from typing import List\nselect = 1",
            "<p>select * from users</p>",
            "#include <stdio.h>\nint main(void);",
            "git commit -m 'select * from x'\ngit push",
        ] {
            assert!(!is_sql(text), "{text}");
        }
    }

    #[test]
    fn only_the_start_of_a_long_text_is_looked_at() {
        let long_prose = "word ".repeat(SAMPLE_BYTES / 5 + 10);
        assert!(!is_sql(&format!("{long_prose}\nselect * from t")));
        assert!(is_sql(&format!("select * from t\n{long_prose}")));
    }

    #[test]
    fn text_that_is_not_utf8_or_ascii_is_handled() {
        assert!(is_sql("select navn from kunder where by = 'Tromsø' -- æøå"));
        assert!(!is_sql("æøå ÆØÅ"));
        assert_eq!(detect_language(&[0xFF, 0xFE, b's', 0x00, 0xE5]), NORMAL_TEXT);
        // A sample cut in the middle of a character must not panic.
        let cut = "å".repeat(SAMPLE_BYTES);
        assert_eq!(detect_language(cut.as_bytes()), NORMAL_TEXT);
    }

    #[test]
    fn tokens_know_their_place_on_the_line() {
        let tokens = tokenize("select a.b -- note\nfrom t; /* x\ny */ go. \n'it''s'");
        let texts: Vec<&str> = tokens.list.iter().map(|token| token.text).collect();
        assert_eq!(texts, ["select", "a", ".", "b", "from", "t", ";", "go", SENTENCE_END, STRING]);
        let starts: Vec<&str> = tokens.list.iter().filter(|token| token.line_start).map(|token| token.text).collect();
        assert_eq!(starts, ["select", "from", "go", STRING]);
        let ends: Vec<&str> = tokens.list.iter().filter(|token| token.line_end).map(|token| token.text).collect();
        assert_eq!(ends, ["b", ";", SENTENCE_END, STRING]);
        assert!(!tokens.line_comment);
        assert!(tokenize("  -- only a comment\nx").line_comment);
    }
}
