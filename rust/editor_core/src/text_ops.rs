//! Text transformations behind the Edit menu: Convert Case to, Line
//! Operations and the customised date and time.
//!
//! They follow Notepad++'s own code (`ScintillaEditView::changeCase`,
//! `sortLines`, `removeAnyDuplicateLines`, `Notepad_plus::removeDuplicateLines`
//! and `removeEmptyLine`, and the sorters in `Sorters.h`), quirks included, so
//! that a command gives the same result here as there. The editor hands over
//! text as UTF-8 and gets the new text back; it decides which text that is.

use std::cmp::Ordering;
use std::collections::HashSet;

use crate::ffi::{CommentMode, CommentResult, CommentSymbols, LineSort, LinesResult, TabConversion, TabsResult, TextCase};

/// A small generator for the commands that shuffle: the same seed gives the
/// same result, which the tests rely on. The caller supplies the seed.
struct Random(u64);

impl Random {
    fn new(seed: u64) -> Self {
        // Zero would stay zero for ever.
        Self(seed ^ 0x9E37_79B9_7F4A_7C15 | 1)
    }

    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }

    /// A number below `bound`.
    fn below(&mut self, bound: usize) -> usize {
        (self.next() % bound as u64) as usize
    }
}

// --- Convert Case to ----------------------------------------------------------------

/// Upper and lower case as Windows does them for Notepad++: always one
/// character for one, so "ß" stays as it is instead of becoming "SS".
fn upper(character: char) -> char {
    let mut mapped = character.to_uppercase();
    match (mapped.next(), mapped.next()) {
        (Some(single), None) => single,
        _ => character,
    }
}

fn lower(character: char) -> char {
    let mut mapped = character.to_lowercase();
    match (mapped.next(), mapped.next()) {
        (Some(single), None) => single,
        _ => character,
    }
}

fn is_single_quote(character: char) -> bool {
    matches!(character, '\'' | '\u{2019}' | '\u{2018}')
}

/// Converts the case of `text`, which is UTF-8. Text that is not valid UTF-8
/// is returned as it is rather than damaged.
pub fn convert_case(text: &[u8], case: TextCase, seed: u64) -> Vec<u8> {
    let Ok(text) = std::str::from_utf8(text) else {
        return text.to_vec();
    };
    let mut characters: Vec<char> = text.chars().collect();
    change_case(&mut characters, case, seed);
    characters.into_iter().collect::<String>().into_bytes()
}

fn change_case(text: &mut [char], case: TextCase, seed: u64) {
    let count = text.len();
    match case {
        TextCase::Upper => text.iter_mut().for_each(|character| *character = upper(*character)),
        TextCase::Lower => text.iter_mut().for_each(|character| *character = lower(*character)),
        TextCase::ProperForce | TextCase::ProperBlend => {
            let force = case == TextCase::ProperForce;
            for index in 0..count {
                if !text[index].is_alphabetic() {
                    continue;
                }
                // The letter after an apostrophe inside a word stays small: "Don't".
                let after_apostrophe = index >= 2 && is_single_quote(text[index - 1]) && text[index - 2].is_alphanumeric();
                let starts_word = index == 0 || !text[index - 1].is_alphanumeric();
                if !after_apostrophe && starts_word {
                    text[index] = upper(text[index]);
                } else if force {
                    text[index] = lower(text[index]);
                }
            }
        }
        TextCase::SentenceForce | TextCase::SentenceBlend => {
            let force = case == TextCase::SentenceForce;
            let mut new_sentence = true;
            // An empty line (two line ends in a row) also starts a sentence.
            let (mut was_cr, mut was_lf) = (false, false);
            for index in 0..count {
                let character = text[index];
                if character.is_alphabetic() {
                    if new_sentence {
                        text[index] = upper(character);
                        new_sentence = false;
                    } else if force {
                        text[index] = lower(character);
                    }
                    was_cr = false;
                    was_lf = false;
                    // The word "I" on its own.
                    let before = index >= 1 && (text[index - 1].is_whitespace() || matches!(text[index - 1], '(' | '"'));
                    let after = index + 1 < count && (text[index + 1].is_whitespace() || text[index + 1] == '\'');
                    if text[index] == 'i' && before && after {
                        text[index] = 'I';
                    }
                } else if matches!(character, '.' | '!' | '?') {
                    // Not inside "3.14" or "file.txt".
                    new_sentence = !(index + 1 == count || text[index + 1].is_alphanumeric());
                } else if character == '\r' {
                    if was_cr {
                        new_sentence = true;
                    } else {
                        was_cr = true;
                    }
                } else if character == '\n' {
                    if was_lf {
                        new_sentence = true;
                    } else {
                        was_lf = true;
                    }
                }
            }
        }
        TextCase::Invert => {
            for character in text.iter_mut() {
                *character = if character.is_lowercase() { upper(*character) } else { lower(*character) };
            }
        }
        TextCase::Random => {
            let mut random = Random::new(seed);
            for character in text.iter_mut().filter(|character| character.is_alphabetic()) {
                *character = if random.next() & 1 == 1 { upper(*character) } else { lower(*character) };
            }
        }
        _ => {}
    }
}

// --- Line Operations ------------------------------------------------------------------

fn unchanged(text: &[u8]) -> LinesResult {
    LinesResult { text: text.to_vec(), changed: false, failed_line: -1 }
}

fn result(original: &[u8], text: Vec<u8>) -> LinesResult {
    LinesResult { changed: text != original, text, failed_line: -1 }
}

/// Splits at every occurrence of `separator`, as Notepad++'s `stringSplit`
/// does with the document's line ending.
fn split<'a>(text: &'a [u8], separator: &[u8]) -> Vec<&'a [u8]> {
    if separator.is_empty() {
        return vec![text];
    }
    let mut parts = Vec::new();
    let mut start = 0;
    let mut at = 0;
    while at + separator.len() <= text.len() {
        if &text[at..at + separator.len()] == separator {
            parts.push(&text[start..at]);
            at += separator.len();
            start = at;
        } else {
            at += 1;
        }
    }
    parts.push(&text[start..]);
    parts
}

/// The lines of a block of whole lines. Unless the block runs to the end of
/// the document, its last line ending is the block's end and not the start of
/// one more, empty line.
fn block_lines<'a>(text: &'a [u8], eol: &[u8], entire_document: bool) -> Vec<&'a [u8]> {
    let mut lines = split(text, eol);
    if !entire_document && lines.last().is_some_and(|last| last.is_empty()) {
        lines.pop();
    }
    lines
}

fn join_block(lines: &[&[u8]], eol: &[u8], entire_document: bool) -> Vec<u8> {
    let mut joined = lines.join(eol);
    if !entire_document {
        joined.extend_from_slice(eol);
    }
    joined
}

/// The part of a line a sort goes by: all of it, or the columns of a column
/// selection (`from` and `to` are byte offsets into the line; equal offsets
/// mean "from there to the end").
fn sort_key(line: &[u8], from: usize, to: usize) -> &[u8] {
    if to == 0 {
        line
    } else if line.len() < from {
        &[]
    } else if from == to {
        &line[from..]
    } else {
        &line[from..to.min(line.len())]
    }
}

fn is_digit(text: &[u8], index: usize) -> bool {
    text.get(index).is_some_and(u8::is_ascii_digit)
}

/// The order "Sort Lines As Integers" puts two lines in: runs of digits count
/// as numbers of any length, with a minus sign in front if there is one, and
/// what lies between them is compared as text.
fn compare_integers(a: &[u8], b: &[u8]) -> Ordering {
    let (mut a_at, mut b_at) = (0, 0);
    loop {
        if a_at >= a.len() || b_at >= b.len() {
            return a[a_at.min(a.len())..].cmp(&b[b_at.min(b.len())..]);
        }
        let negative = |text: &[u8], at: usize| !is_digit(text, at) && text[at] == b'-' && is_digit(text, at + 1);
        let (a_negative, b_negative) = (negative(a, a_at), negative(b, b_at));
        let (a_number, b_number) = (is_digit(a, a_at) || a_negative, is_digit(b, b_at) || b_negative);

        if a_number != b_number {
            // A number against text: by the characters themselves.
            let difference = a[a_at].cmp(&b[b_at]);
            a_at += 1;
            b_at += 1;
            if difference != Ordering::Equal {
                return difference;
            }
        } else if a_number {
            if a_negative != b_negative {
                return if a_negative { Ordering::Less } else { Ordering::Greater };
            }
            if a_negative {
                a_at += 1;
                b_at += 1;
            }
            let end_of_digits = |text: &[u8], from: usize| (from..text.len()).find(|at| !text[*at].is_ascii_digit()).unwrap_or(text.len());
            let (a_end, b_end) = (end_of_digits(a, a_at), end_of_digits(b, b_at));
            let skip_zeros = |text: &[u8], at: &mut usize| {
                let start = *at;
                while *at < text.len() && text[*at] == b'0' {
                    *at += 1;
                }
                *at - start
            };
            let (a_zeros, b_zeros) = (skip_zeros(a, &mut a_at), skip_zeros(b, &mut b_at));
            // More digits is the bigger number; the other way round below zero.
            let by_size = |order: Ordering| if a_negative { order.reverse() } else { order };
            let (a_length, b_length) = (a_end.saturating_sub(a_at), b_end.saturating_sub(b_at));
            if a_length != b_length {
                return by_size(a_length.cmp(&b_length));
            }
            let mut difference = Ordering::Equal;
            while difference == Ordering::Equal && is_digit(a, a_at) && is_digit(b, b_at) {
                difference = by_size(a[a_at].cmp(&b[b_at]));
                a_at += 1;
                b_at += 1;
            }
            // The same number: the one written with more leading zeros first.
            let difference = difference.then(b_zeros.cmp(&a_zeros));
            if difference != Ordering::Equal {
                return difference;
            }
        } else {
            if a[a_at] == b'-' {
                a_at += 1;
            }
            if b[b_at] == b'-' {
                b_at += 1;
            }
            let end_of_text = |text: &[u8], from: usize| {
                (from..text.len()).find(|at| text[*at].is_ascii_digit() || text[*at] == b'-').unwrap_or(text.len())
            };
            let (a_end, b_end) = (end_of_text(a, a_at), end_of_text(b, b_at));
            let difference = a[a_at.min(a.len())..a_end].cmp(&b[b_at.min(b.len())..b_end]);
            if difference != Ordering::Equal {
                return difference;
            }
            a_at = a_end;
            b_at = b_end;
        }
    }
}

/// The number at the start of `text`, the way C's `strtod` reads one from
/// text that holds nothing but digits, signs, separators and white space.
fn leading_number(text: &str) -> Option<f64> {
    let text = text.trim_start();
    let bytes = text.as_bytes();
    let mut end = usize::from(bytes.first().is_some_and(|first| matches!(first, b'-' | b'+')));
    let digits_from = |mut at: usize| {
        let start = at;
        while bytes.get(at).is_some_and(u8::is_ascii_digit) {
            at += 1;
        }
        (at, at - start)
    };
    let (after_whole, whole_digits) = digits_from(end);
    end = after_whole;
    let mut fraction_digits = 0;
    if bytes.get(end) == Some(&b'.') {
        let (after_fraction, digits) = digits_from(end + 1);
        fraction_digits = digits;
        // A dot with nothing around it is no number, and neither is "5." more
        // than "5": the dot is only taken along with digits on either side.
        if whole_digits > 0 || digits > 0 {
            end = after_fraction;
        }
    }
    if whole_digits + fraction_digits == 0 {
        return None;
    }
    text[..end].parse().ok()
}

/// Sorts lines as numbers with the given decimal separator. Lines that hold
/// only white space come first (last when descending); a line that is no
/// number stops the sort and is reported by its index.
fn sort_as_decimals<'a>(lines: &[&'a [u8]], separator: u8, descending: bool, from: usize, to: usize) -> Result<Vec<&'a [u8]>, usize> {
    let mut numbers: Vec<(f64, &[u8])> = Vec::with_capacity(lines.len());
    let mut empties = Vec::new();
    for (index, line) in lines.iter().enumerate() {
        let key = sort_key(line, from, to);
        let admissible = |byte: &u8| byte.is_ascii_digit() || matches!(byte, b' ' | b'\t' | b'\r' | b'\n' | b'-') || *byte == separator;
        let key = &key[..key.iter().position(|byte| !admissible(byte)).unwrap_or(key.len())];
        let prepared: String = key.iter().map(|byte| if *byte == separator { '.' } else { *byte as char }).collect();
        if prepared.trim_matches([' ', '\t', '\r', '\n']).is_empty() {
            empties.push(*line);
        } else {
            numbers.push((leading_number(&prepared).ok_or(index)?, *line));
        }
    }
    numbers.sort_by(|a, b| if descending { b.0.total_cmp(&a.0) } else { a.0.total_cmp(&b.0) });
    let numbers = numbers.into_iter().map(|(_, line)| line);
    Ok(if descending { numbers.chain(empties).collect() } else { empties.into_iter().chain(numbers).collect() })
}

fn compare_ignoring_ascii_case(a: &[u8], b: &[u8]) -> Ordering {
    a.iter().map(u8::to_ascii_lowercase).cmp(b.iter().map(u8::to_ascii_lowercase))
}

/// Length as Notepad++ counts it: in UTF-16 units.
fn utf16_length(line: &[u8]) -> usize {
    String::from_utf8_lossy(line).encode_utf16().count()
}

/// Sorts a block of whole lines. `text` is the block, `eol` the document's
/// line ending, and `entire_document` whether the block runs to the end of
/// the document. `from_column` and `to_column` are the byte offsets of a
/// column selection within each line, or both 0 to sort by whole lines.
#[allow(clippy::too_many_arguments)]
pub fn sort_lines(
    text: &[u8], eol: &str, entire_document: bool, sort: LineSort, descending: bool, from_column: usize, to_column: usize, seed: u64,
) -> LinesResult {
    let eol = eol.as_bytes();
    let mut lines = block_lines(text, eol, entire_document);
    let key = |line: &[u8]| -> Vec<u8> { sort_key(line, from_column, to_column).to_vec() };
    let ordered = |order: Ordering| if descending { order.reverse() } else { order };
    match sort {
        LineSort::Lexicographic => lines.sort_by(|a, b| ordered(key(a).cmp(&key(b)))),
        LineSort::LexicographicIgnoringCase => lines.sort_by(|a, b| ordered(compare_ignoring_ascii_case(&key(a), &key(b)))),
        LineSort::Integer => lines.sort_by(|a, b| ordered(compare_integers(&key(a), &key(b)))),
        LineSort::Length => lines.sort_by(|a, b| ordered(utf16_length(&key(a)).cmp(&utf16_length(&key(b))))),
        LineSort::DecimalComma | LineSort::DecimalDot => {
            let separator = if sort == LineSort::DecimalComma { b',' } else { b'.' };
            match sort_as_decimals(&lines, separator, descending, from_column, to_column) {
                Ok(sorted) => lines = sorted,
                Err(index) => return LinesResult { text: text.to_vec(), changed: false, failed_line: index as i64 },
            }
        }
        LineSort::Reverse => lines.reverse(),
        LineSort::Random => {
            let mut random = Random::new(seed);
            for last in (1..lines.len()).rev() {
                lines.swap(last, random.below(last + 1));
            }
        }
        _ => return unchanged(text),
    }
    result(text, join_block(&lines, eol, entire_document))
}

/// Removes every line that has occurred before in the block, keeping the
/// first of each.
pub fn remove_duplicate_lines(text: &[u8], eol: &str, entire_document: bool) -> LinesResult {
    let eol = eol.as_bytes();
    let mut lines = block_lines(text, eol, entire_document);
    let mut seen = HashSet::new();
    lines.retain(|line| seen.insert(*line));
    result(text, join_block(&lines, eol, entire_document))
}

/// A line with its line ending, and where the line ending starts.
fn lines_with_endings(text: &[u8]) -> Vec<(&[u8], usize)> {
    let mut lines = Vec::new();
    let mut start = 0;
    let mut at = 0;
    while at < text.len() {
        let ending = match text[at] {
            b'\r' if text.get(at + 1) == Some(&b'\n') => 2,
            b'\r' | b'\n' => 1,
            _ => 0,
        };
        if ending > 0 {
            lines.push((&text[start..at + ending], at - start));
            start = at + ending;
            at = start;
        } else {
            at += 1;
        }
    }
    // What follows the last line ending is a line too, even when it is empty.
    lines.push((&text[start..], text.len() - start));
    lines
}

/// Removes lines that repeat the line before them. `text` is a block of
/// whole lines and `ends_document` tells whether it runs to the end of the
/// document.
pub fn remove_consecutive_duplicate_lines(text: &[u8], ends_document: bool) -> LinesResult {
    let lines = lines_with_endings(text);
    let mut kept: Vec<(&[u8], usize)> = Vec::with_capacity(lines.len());
    for line in lines {
        // Lines are compared with their line ending, as Notepad++ does.
        if kept.last().is_none_or(|previous| previous.0 != line.0 || line.0.is_empty()) {
            kept.push(line);
        }
    }
    // A last line without line ending never equals the one before it that
    // way. If their text is the same, the earlier one goes.
    if ends_document && kept.len() >= 2 {
        let (last, last_text) = kept[kept.len() - 1];
        let (previous, previous_text) = kept[kept.len() - 2];
        if !last.is_empty() && last_text == last.len() && last == &previous[..previous_text] {
            kept.remove(kept.len() - 2);
        }
    }
    result(text, kept.iter().flat_map(|(line, _)| line.iter().copied()).collect())
}

/// Removes empty lines from a block that starts at the start of a line; with
/// `blank_too` also lines that hold only spaces and tabs. Where the block
/// ends the document, no empty line is left at the end either.
pub fn remove_empty_lines(text: &[u8], blank_too: bool, ends_document: bool) -> LinesResult {
    let empty = |content: &[u8]| if blank_too { content.iter().all(|byte| matches!(byte, b' ' | b'\t')) } else { content.is_empty() };
    let mut kept: Vec<(&[u8], usize)> = lines_with_endings(text)
        .into_iter()
        // What has no line ending is the block's last, perhaps unfinished line.
        .filter(|(line, text_length)| *text_length == line.len() || !empty(&line[..*text_length]))
        .collect();
    let mut joined: Vec<u8>;
    if ends_document && kept.last().is_some_and(|(line, _)| empty(line)) {
        // The document's last line is empty: it goes, with the line ending
        // of the line before it.
        kept.pop();
        joined = kept.iter().flat_map(|(line, _)| line.iter().copied()).collect();
        if let Some((line, text_length)) = kept.last() {
            joined.truncate(joined.len() - (line.len() - text_length));
        }
    } else {
        joined = kept.iter().flat_map(|(line, _)| line.iter().copied()).collect();
    }
    result(text, joined)
}

// --- Blank Operations ----------------------------------------------------------------------

/// Removes spaces and tabs from the start of each line, from the end, or both.
pub fn trim_lines(text: &[u8], leading: bool, trailing: bool) -> LinesResult {
    let blank = |byte: &u8| matches!(byte, b' ' | b'\t');
    let mut trimmed = Vec::with_capacity(text.len());
    for (line, text_length) in lines_with_endings(text) {
        let content = &line[..text_length];
        let start = if leading { content.iter().take_while(|byte| blank(byte)).count() } else { 0 };
        let end = if trailing { text_length - content.iter().rev().take_while(|byte| blank(byte)).count() } else { text_length };
        trimmed.extend_from_slice(&content[start.min(end)..end]);
        trimmed.extend_from_slice(&line[text_length..]);
    }
    result(text, trimmed)
}

/// Replaces each tab in a line by the spaces that reach the same column.
/// Returns the new line and where a caret at byte `caret` of the old one is.
fn tabs_to_spaces(source: &[u8], tab_width: usize, caret: usize) -> (Vec<u8>, usize) {
    let mut converted = Vec::with_capacity(source.len());
    let (mut column, mut new_caret) = (0, 0);
    for (index, byte) in source.iter().enumerate() {
        let before_caret = index < caret;
        if *byte == b'\t' {
            let spaces = tab_width - column % tab_width;
            converted.extend(std::iter::repeat_n(b' ', spaces));
            column += spaces;
            new_caret += if before_caret { spaces } else { 0 };
        } else {
            converted.push(*byte);
            new_caret += usize::from(before_caret);
            // Bytes that continue a UTF-8 character take no column.
            column += usize::from(byte & 0xC0 != 0x80);
        }
    }
    (converted, new_caret)
}

/// Replaces runs of spaces that reach a tab stop by tabs, everywhere in the
/// line or only before its first other character. This is Notepad++'s
/// `wsTabConvert`, step for step: a single space is only replaced when a
/// space or a tab follows it, and spaces in front of a tab are swallowed by
/// that tab.
fn spaces_to_tabs(source: &[u8], tab_width: usize, only_leading: bool, caret: usize) -> (Vec<u8>, usize) {
    let at = |index: usize| source.get(index).copied().unwrap_or(0);
    let mut converted = Vec::with_capacity(source.len());
    let mut new_caret = 0;
    let (mut column, mut tab_stop) = (0, tab_width - 1);
    // Spaces seen from `index` on that have not been written yet.
    let mut pending = 0;
    let mut past_indent = false;
    let mut index = 0;
    'bytes: while at(index) != 0 {
        if !past_indent {
            while at(index + pending) == b' ' {
                if column + pending != tab_stop {
                    pending += 1;
                    continue;
                }
                tab_stop += tab_width;
                if pending >= 1 {
                    converted.push(b'\t');
                    index += pending;
                    column += pending + 1;
                    pending = 0;
                    new_caret += usize::from(index <= caret);
                    index += 1;
                    continue 'bytes;
                } else if matches!(at(index + 1), b' ' | b'\t') {
                    // One space at a tab stop becomes a tab when white space follows.
                    converted.push(b'\t');
                    index += 1;
                    column += 1;
                    new_caret += usize::from(index <= caret);
                } else {
                    converted.push(at(index));
                    column += 1;
                    new_caret += usize::from(index <= caret);
                    index += 1;
                    continue 'bytes;
                }
            }
            if at(index) == b' ' && at(index + pending) == b'\t' {
                converted.push(b'\t');
                index += pending;
                column = tab_stop + 1;
                tab_stop += tab_width;
                pending = 0;
                new_caret += usize::from(index <= caret);
                index += 1;
                continue;
            }
        }
        if only_leading {
            past_indent = true;
        }
        let byte = at(index);
        if byte == 0 {
            break;
        }
        converted.push(byte);
        pending = 0;
        if byte == b'\t' {
            column = tab_stop + 1;
            tab_stop += tab_width;
        } else if byte & 0xC0 != 0x80 {
            column += 1;
            if column % tab_width == 0 {
                tab_stop += tab_width;
            }
        }
        new_caret += usize::from(index < caret);
        index += 1;
    }
    (converted, new_caret)
}

/// Converts between tabs and spaces in a block of whole lines. `caret_line`
/// and `caret_offset` say where the caret is, as a line of the block and a
/// byte offset into it; the result says where it is in that line afterwards.
pub fn convert_tabs(text: &[u8], tab_width: usize, conversion: TabConversion, caret_line: usize, caret_offset: usize) -> TabsResult {
    let tab_width = tab_width.max(1);
    let mut converted = Vec::with_capacity(text.len());
    let mut caret = caret_offset;
    let mut changed = false;
    for (index, (line, text_length)) in lines_with_endings(text).into_iter().enumerate() {
        let content = &line[..text_length];
        let line_caret = if index == caret_line { caret_offset } else { 0 };
        let (new_content, new_caret) = match conversion {
            TabConversion::TabsToSpaces if !content.contains(&b'\t') => (content.to_vec(), line_caret),
            TabConversion::TabsToSpaces => tabs_to_spaces(content, tab_width, line_caret),
            TabConversion::SpacesToTabsLeading => spaces_to_tabs(content, tab_width, true, line_caret),
            TabConversion::SpacesToTabsAll => spaces_to_tabs(content, tab_width, false, line_caret),
            _ => (content.to_vec(), line_caret),
        };
        if new_content != content {
            changed = true;
            if index == caret_line {
                caret = new_caret;
            }
        }
        converted.extend_from_slice(&new_content);
        converted.extend_from_slice(&line[text_length..]);
    }
    TabsResult { text: converted, changed, caret_offset: caret }
}

// --- Comment/Uncomment ---------------------------------------------------------------------

fn starts_with_ignoring_case(text: &[u8], symbol: &[u8]) -> bool {
    text.len() >= symbol.len() && text[..symbol.len()].eq_ignore_ascii_case(symbol)
}

/// Comments, uncomments or toggles each line of a block, as Notepad++'s
/// `doBlockComment` does: with the language's line symbol, or, when the
/// language has none (`wrap`), by putting its start and end symbols around
/// each line. Text is commented after the line's indent, and an uncommented
/// line gives up one space after the symbol along with it.
///
/// `block` runs from the start of the first line to the end of the last
/// one's text. `selection_start` and `selection_end` are where the selection
/// is, as offsets into the block; the result says where they are afterwards.
pub fn comment_lines(
    block: &[u8], selection_start: usize, selection_end: usize, mode: CommentMode, symbols: &CommentSymbols, wrap: bool,
) -> CommentResult {
    let line_symbol = symbols.line.as_bytes();
    let (start_symbol, end_symbol) = (symbols.start.as_bytes(), symbols.end.as_bytes());
    let comment = [line_symbol, if symbols.space_after_line_symbol { b" " } else { b"" }].concat();
    let (opening, closing) = ([start_symbol, b" "].concat(), [b" ", end_symbol].concat());

    let lines = lines_with_endings(block);
    let last = lines.len() - 1;
    // Positions are offsets into the text as it is while it is being rewritten.
    let (mut start, mut end) = (selection_start as isize, selection_end as isize);
    let mut rewritten = Vec::with_capacity(block.len() + lines.len() * (comment.len() + opening.len() + closing.len()));
    let mut uncommented = 0;

    for (index, (line, text_length)) in lines.iter().enumerate() {
        let (first, is_last) = (index == 0, index == last);
        let content = &line[..*text_length];
        let line_start = rewritten.len() as isize;
        let line_end = line_start + content.len() as isize;
        let mut indent = content.iter().take_while(|byte| matches!(byte, b' ' | b'\t')).count();
        // Empty lines are left alone, unless the language comments them too.
        if indent == content.len() && !symbols.empty_lines_too {
            rewritten.extend_from_slice(line);
            continue;
        }
        if symbols.at_line_start {
            indent = 0;
        }
        let text = &content[indent..];
        let line_indent = line_start + indent as isize;
        // Where the end of the selection is after `removed` bytes went from this line.
        let end_after_removal = |end: isize, removed: isize| {
            if end > line_indent + removed {
                end - removed
            } else if end > line_indent {
                // Not onto the line ending of the line before.
                line_indent + isize::from(line_indent == line_start && !first)
            } else {
                end
            }
        };

        if mode != CommentMode::Comment {
            if !wrap && starts_with_ignoring_case(text, line_symbol) {
                let with_space = comment.len() > line_symbol.len() && text.get(line_symbol.len()) == Some(&b' ');
                let removed = line_symbol.len() + usize::from(with_space);
                rewritten.extend_from_slice(&content[..indent]);
                rewritten.extend_from_slice(&text[removed..]);
                rewritten.extend_from_slice(&line[*text_length..]);
                let removed = removed as isize;
                if first {
                    start = if start > line_indent + removed { start - removed } else { start.min(line_indent) };
                }
                end = if is_last { end_after_removal(end, removed) } else { end - removed };
                uncommented += 1;
                continue;
            }
            let wrapped = wrap
                && starts_with_ignoring_case(text, start_symbol)
                && text.len() >= end_symbol.len()
                && text[text.len() - end_symbol.len()..].eq_ignore_ascii_case(end_symbol);
            if wrapped {
                let opening_length = start_symbol.len() + usize::from(text.get(start_symbol.len()) == Some(&b' '));
                let space_before_closing = text.len() > end_symbol.len() && text[text.len() - end_symbol.len() - 1] == b' ';
                let closing_length = end_symbol.len() + usize::from(space_before_closing);
                // The two symbols must not share characters, as in "/*/".
                if opening_length + closing_length <= text.len() {
                    rewritten.extend_from_slice(&content[..indent]);
                    rewritten.extend_from_slice(&text[opening_length..text.len() - closing_length]);
                    rewritten.extend_from_slice(&line[*text_length..]);
                    let (opened, closed) = (opening_length as isize, closing_length as isize);
                    if first {
                        start = if start > line_end - closed {
                            line_end - opened - closed
                        } else if start > line_indent + opened {
                            start - opened
                        } else {
                            start.min(line_indent)
                        };
                    }
                    end = if !is_last || end > line_end {
                        end - opened - closed
                    } else if end > line_end - closed {
                        line_end - opened - closed
                    } else {
                        end_after_removal(end, opened)
                    };
                    uncommented += 1;
                    continue;
                }
            }
        }

        if mode == CommentMode::Uncomment {
            rewritten.extend_from_slice(line);
            continue;
        }
        rewritten.extend_from_slice(&content[..indent]);
        let (added_before, added_after) = if wrap { (opening.len() as isize, closing.len() as isize) } else { (comment.len() as isize, 0) };
        rewritten.extend_from_slice(if wrap { &opening } else { &comment });
        rewritten.extend_from_slice(text);
        if wrap {
            rewritten.extend_from_slice(&closing);
        }
        rewritten.extend_from_slice(&line[*text_length..]);
        if first && start >= line_indent {
            start += added_before;
        }
        end += if !is_last || end > line_end {
            added_before + added_after
        } else if end >= line_indent {
            added_before
        } else {
            0
        };
    }

    CommentResult {
        changed: rewritten != block,
        text: rewritten,
        selection_start: start.max(0) as usize,
        selection_end: end.max(0) as usize,
        uncommented,
    }
}

// --- Date and time ---------------------------------------------------------------------

/// Formats a date and time with a Windows format picture, the kind Notepad++'s
/// "Date Time (customized)" takes: `yyyy-MM-dd HH:mm:ss`. Understood are the
/// numeric pictures (y, M, d, H, h, m, s), `tt` and `t` for AM or PM, and text
/// in single quotes; everything else is copied.
pub fn format_date_time(picture: &str, year: i32, month: u32, day: u32, hour: u32, minute: u32, second: u32) -> String {
    let characters: Vec<char> = picture.chars().collect();
    let mut formatted = String::new();
    let mut at = 0;
    while at < characters.len() {
        let character = characters[at];
        if character == '\'' {
            // Quoted text, with '' for a quote character.
            at += 1;
            while at < characters.len() {
                if characters[at] == '\'' {
                    if characters.get(at + 1) == Some(&'\'') {
                        formatted.push('\'');
                        at += 2;
                        continue;
                    }
                    break;
                }
                formatted.push(characters[at]);
                at += 1;
            }
            at += 1;
            continue;
        }
        let run = characters[at..].iter().take_while(|next| **next == character).count();
        let padded = |value: u32| if run >= 2 { format!("{value:02}") } else { value.to_string() };
        match character {
            'y' if run >= 3 => formatted.push_str(&format!("{year:04}")),
            'y' => formatted.push_str(&padded(year.rem_euclid(100) as u32)),
            'M' => formatted.push_str(&padded(month)),
            'd' => formatted.push_str(&padded(day)),
            'H' => formatted.push_str(&padded(hour)),
            'h' => formatted.push_str(&padded(if hour % 12 == 0 { 12 } else { hour % 12 })),
            'm' => formatted.push_str(&padded(minute)),
            's' => formatted.push_str(&padded(second)),
            't' => formatted.push_str(match (hour < 12, run >= 2) {
                (true, true) => "AM",
                (false, true) => "PM",
                (true, false) => "A",
                (false, false) => "P",
            }),
            _ => formatted.extend(std::iter::repeat_n(character, run)),
        }
        at += run;
    }
    formatted
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cased(text: &str, case: TextCase) -> String {
        String::from_utf8(convert_case(text.as_bytes(), case, 7)).unwrap()
    }

    #[test]
    fn upper_and_lower_case_keep_one_character_for_one() {
        assert_eq!(cased("Blåbær og Rømme", TextCase::Upper), "BLÅBÆR OG RØMME");
        assert_eq!(cased("BLÅBÆR og Rømme", TextCase::Lower), "blåbær og rømme");
        // German sharp s has no single upper-case letter.
        assert_eq!(cased("straße", TextCase::Upper), "STRAßE");
        assert_eq!(cased("x2 = y_1;", TextCase::Upper), "X2 = Y_1;");
    }

    #[test]
    fn proper_case_capitalises_words() {
        assert_eq!(cased("the QUICK brown fox", TextCase::ProperForce), "The Quick Brown Fox");
        assert_eq!(cased("the QUICK brown fox", TextCase::ProperBlend), "The QUICK Brown Fox");
        // After an apostrophe inside a word the letter stays small.
        assert_eq!(cased("don't STOP o'neil", TextCase::ProperForce), "Don't Stop O'neil");
        assert_eq!(cased("it’s", TextCase::ProperForce), "It’s");
        // Digits are part of a word, other characters end it.
        assert_eq!(cased("2nd place, første-plass", TextCase::ProperForce), "2nd Place, Første-Plass");
        assert_eq!(cased("'quoted' text", TextCase::ProperForce), "'Quoted' Text");
    }

    #[test]
    fn sentence_case_capitalises_sentences() {
        assert_eq!(cased("hello WORLD. how are YOU? fine!", TextCase::SentenceForce), "Hello world. How are you? Fine!");
        assert_eq!(cased("hello WORLD. how are YOU?", TextCase::SentenceBlend), "Hello WORLD. How are YOU?");
        // A dot inside a number or a name ends nothing.
        assert_eq!(cased("version 3.14 of file.txt works", TextCase::SentenceForce), "Version 3.14 of file.txt works");
        // The word "i" on its own.
        assert_eq!(cased("when i think i'm right", TextCase::SentenceForce), "When I think I'm right");
        // An empty line starts a sentence; a single line break does not.
        assert_eq!(cased("one\ntwo\n\nthree", TextCase::SentenceForce), "One\ntwo\n\nThree");
        assert_eq!(cased("one\r\n\r\ntwo", TextCase::SentenceForce), "One\r\n\r\nTwo");
    }

    #[test]
    fn invert_and_random_case() {
        assert_eq!(cased("Hello Wörld 42", TextCase::Invert), "hELLO wÖRLD 42");
        let random = cased("the quick brown fox jumps over the lazy dog", TextCase::Random);
        assert_eq!(random.to_lowercase(), "the quick brown fox jumps over the lazy dog");
        assert!(random.chars().any(char::is_uppercase) && random.chars().any(char::is_lowercase));
        // The same seed gives the same text, another seed another one.
        assert_eq!(random, cased("the quick brown fox jumps over the lazy dog", TextCase::Random));
        let other = String::from_utf8(convert_case(b"the quick brown fox jumps over the lazy dog", TextCase::Random, 8)).unwrap();
        assert_ne!(random, other);
    }

    #[test]
    fn text_that_is_not_utf8_is_left_alone() {
        assert_eq!(convert_case(&[b'a', 0xFF, b'b'], TextCase::Upper, 0), [b'a', 0xFF, b'b']);
        assert_eq!(convert_case(b"", TextCase::Upper, 0), b"");
    }

    fn sorted(text: &str, sort: LineSort, descending: bool) -> String {
        let outcome = sort_lines(text.as_bytes(), "\n", true, sort, descending, 0, 0, 3);
        assert_eq!(outcome.failed_line, -1, "{text:?}");
        String::from_utf8(outcome.text).unwrap()
    }

    #[test]
    fn lexicographic_sorts() {
        assert_eq!(sorted("pear\napple\nBanana\ncherry", LineSort::Lexicographic, false), "Banana\napple\ncherry\npear");
        assert_eq!(sorted("pear\napple\nBanana\ncherry", LineSort::Lexicographic, true), "pear\ncherry\napple\nBanana");
        assert_eq!(sorted("pear\napple\nBanana\ncherry", LineSort::LexicographicIgnoringCase, false), "apple\nBanana\ncherry\npear");
        // Lines that only differ in case keep their order.
        assert_eq!(sorted("b\nA\na\nB", LineSort::LexicographicIgnoringCase, false), "A\na\nb\nB");
        assert_eq!(sorted("b\nA\na\nB", LineSort::LexicographicIgnoringCase, true), "b\nB\nA\na");
    }

    #[test]
    fn the_empty_last_line_of_a_document_is_sorted_with_the_others() {
        // As in Notepad++: a document that ends with a line ending has an
        // empty last line, and that one sorts to the top.
        assert_eq!(sorted("b\na\n", LineSort::Lexicographic, false), "\na\nb");
        // A selection of whole lines keeps its line ending at the end.
        let block = sort_lines(b"b\na\n", "\n", false, LineSort::Lexicographic, false, 0, 0, 0);
        assert_eq!((block.text.as_slice(), block.changed), (&b"a\nb\n"[..], true));
        let windows = sort_lines(b"b\r\na\r\n", "\r\n", false, LineSort::Lexicographic, false, 0, 0, 0);
        assert_eq!(windows.text, b"a\r\nb\r\n");
        // Nothing to do: reported as unchanged.
        assert!(!sort_lines(b"a\nb\n", "\n", false, LineSort::Lexicographic, false, 0, 0, 0).changed);
    }

    #[test]
    fn integer_sort_reads_numbers_inside_the_lines() {
        assert_eq!(sorted("10\n9\n100\n-5\n0", LineSort::Integer, false), "-5\n0\n9\n10\n100");
        assert_eq!(sorted("10\n9\n100\n-5\n0", LineSort::Integer, true), "100\n10\n9\n0\n-5");
        assert_eq!(sorted("file10.txt\nfile9.txt\nfile100.txt", LineSort::Integer, false), "file9.txt\nfile10.txt\nfile100.txt");
        assert_eq!(sorted("-10\n-9\n-100", LineSort::Integer, false), "-100\n-10\n-9");
        // Numbers of any length, and leading zeros only break ties.
        assert_eq!(
            sorted("123456789012345678901234567890\n99999999999999999999\n7", LineSort::Integer, false),
            "7\n99999999999999999999\n123456789012345678901234567890"
        );
        assert_eq!(sorted("7\n007\n07\n8", LineSort::Integer, false), "007\n07\n7\n8");
        assert_eq!(sorted("b2\na10\na2\nb", LineSort::Integer, false), "a2\na10\nb\nb2");
    }

    #[test]
    fn decimal_sorts() {
        assert_eq!(sorted("1.5\n-2\n10\n0.25", LineSort::DecimalDot, false), "-2\n0.25\n1.5\n10");
        assert_eq!(sorted("1.5\n-2\n10\n0.25", LineSort::DecimalDot, true), "10\n1.5\n0.25\n-2");
        assert_eq!(sorted("1,5\n-2\n10\n0,25", LineSort::DecimalComma, false), "-2\n0,25\n1,5\n10");
        // Text after the number is ignored; lines without anything go first, or last when descending.
        assert_eq!(sorted("3 apples\n\n1 pear\n  \n2", LineSort::DecimalDot, false), "\n  \n1 pear\n2\n3 apples");
        assert_eq!(sorted("3 apples\n\n1 pear\n2", LineSort::DecimalDot, true), "3 apples\n2\n1 pear\n");
        assert_eq!(sorted(".5\n-.25\n5.\n1.2.3", LineSort::DecimalDot, false), "-.25\n.5\n1.2.3\n5.");
    }

    #[test]
    fn a_line_that_is_no_number_stops_a_decimal_sort() {
        // Signs and separators with no digits: that looks like a number and is none.
        let outcome = sort_lines(b"2\n-x\n1", "\n", true, LineSort::DecimalDot, false, 0, 0, 0);
        assert_eq!((outcome.failed_line, outcome.changed, outcome.text.as_slice()), (1, false, &b"2\n-x\n1"[..]));
        // A line that starts with other text counts as holding nothing, like an empty one.
        assert_eq!(sorted("2\nabc\n1", LineSort::DecimalDot, false), "abc\n1\n2");
        assert_eq!(sort_lines(b"1\n2\n-", "\n", true, LineSort::DecimalComma, false, 0, 0, 0).failed_line, 2);
        // A dot is no decimal comma: "1.5" is the number 1 there.
        assert_eq!(sorted("1.5\n1,2", LineSort::DecimalComma, false), "1.5\n1,2");
    }

    #[test]
    fn length_reverse_and_random_order() {
        assert_eq!(sorted("ccc\na\nbb\nåå", LineSort::Length, false), "a\nbb\nåå\nccc");
        assert_eq!(sorted("ccc\na\nbb", LineSort::Length, true), "ccc\nbb\na");
        assert_eq!(sorted("1\n2\n3", LineSort::Reverse, false), "3\n2\n1");
        let lines = "1\n2\n3\n4\n5\n6\n7\n8\n9\n10";
        let shuffled = sorted(lines, LineSort::Random, false);
        assert_ne!(shuffled, lines);
        assert_eq!(sorted(&shuffled, LineSort::Integer, false), lines);
        assert_eq!(shuffled, sorted(lines, LineSort::Random, false));
    }

    #[test]
    fn sorting_by_the_columns_of_a_column_selection() {
        // Columns 2 to 4: "30", "10", "20".
        let outcome = sort_lines(b"a 30 x\nb 10 y\nc 20 z", "\n", true, LineSort::Integer, false, 2, 4, 0);
        assert_eq!(outcome.text, b"b 10 y\nc 20 z\na 30 x");
        // From a column to the end of the line, and lines too short to reach it.
        let outcome = sort_lines(b"xxb\nx\nxxa", "\n", true, LineSort::Lexicographic, false, 2, 2, 0);
        assert_eq!(outcome.text, b"x\nxxa\nxxb");
    }

    fn deduplicated(text: &str) -> String {
        String::from_utf8(remove_duplicate_lines(text.as_bytes(), "\n", true).text).unwrap()
    }

    #[test]
    fn removing_duplicate_lines_keeps_the_first_of_each() {
        assert_eq!(deduplicated("a\nb\na\nc\nb"), "a\nb\nc");
        assert_eq!(deduplicated("a\nb\na\n"), "a\nb\n");
        assert!(!remove_duplicate_lines(b"a\nb", "\n", true).changed);
        assert_eq!(remove_duplicate_lines(b"x\nx\ny\n", "\n", false).text, b"x\ny\n");
    }

    fn without_repeats(text: &str) -> String {
        String::from_utf8(remove_consecutive_duplicate_lines(text.as_bytes(), true).text).unwrap()
    }

    #[test]
    fn removing_consecutive_duplicate_lines() {
        assert_eq!(without_repeats("a\na\nb\na\na\na\n"), "a\nb\na\n");
        assert_eq!(without_repeats("a\r\na\r\nb"), "a\r\nb");
        // The last line has no line ending but repeats the one before.
        assert_eq!(without_repeats("a\nb\nb"), "a\nb");
        assert_eq!(without_repeats("a\na"), "a");
        // Empty lines repeat each other too, but the empty end of the document is no line of its own.
        assert_eq!(without_repeats("a\n\n\n\nb\n"), "a\n\nb\n");
        assert_eq!(without_repeats("a\n\n"), "a\n\n");
        assert!(!remove_consecutive_duplicate_lines(b"a\nb\na\n", true).changed);
        // In the middle of a document the line after the block is not looked at.
        assert_eq!(remove_consecutive_duplicate_lines(b"a\na\n", false).text, b"a\n");
    }

    fn without_empty(text: &str, blank_too: bool) -> String {
        String::from_utf8(remove_empty_lines(text.as_bytes(), blank_too, true).text).unwrap()
    }

    #[test]
    fn removing_empty_lines() {
        assert_eq!(without_empty("a\n\nb\n\n\nc", false), "a\nb\nc");
        assert_eq!(without_empty("\n\na\r\n\r\nb", false), "a\r\nb");
        // No empty line is left at the end of the document.
        assert_eq!(without_empty("a\n\nb\n", false), "a\nb");
        assert_eq!(without_empty("a\n\n\n", false), "a");
        // Lines of spaces and tabs count only when asked for.
        assert_eq!(without_empty("a\n  \n\t\nb", false), "a\n  \n\t\nb");
        assert_eq!(without_empty("a\n  \n\t\nb", true), "a\nb");
        assert_eq!(without_empty("a\n \t ", true), "a");
        assert!(!remove_empty_lines(b"a\nb", false, true).changed);
        // A block inside a document keeps the start of its unfinished last line.
        assert_eq!(remove_empty_lines(b"a\n\nb\n", false, false).text, b"a\nb\n");
        assert_eq!(remove_empty_lines(b"\n\nab", false, false).text, b"ab");
    }

    fn trimmed(text: &str, leading: bool, trailing: bool) -> String {
        String::from_utf8(trim_lines(text.as_bytes(), leading, trailing).text).unwrap()
    }

    #[test]
    fn trimming_spaces_and_tabs() {
        let text = "  a b  \n\tc\t\n   \nd";
        assert_eq!(trimmed(text, true, false), "a b  \nc\t\n\nd");
        assert_eq!(trimmed(text, false, true), "  a b\n\tc\n\nd");
        assert_eq!(trimmed(text, true, true), "a b\nc\n\nd");
        // Line endings are kept as they are.
        assert_eq!(trimmed(" a \r\n b \r", true, true), "a\r\nb\r");
        assert!(!trim_lines(b"a\nb", true, true).changed);
    }

    fn tabs(text: &str, conversion: TabConversion) -> String {
        String::from_utf8(convert_tabs(text.as_bytes(), 4, conversion, 0, 0).text).unwrap()
    }

    #[test]
    fn tabs_become_the_spaces_that_reach_the_same_column() {
        assert_eq!(tabs("\tx", TabConversion::TabsToSpaces), "    x");
        assert_eq!(tabs("ab\tx\ty", TabConversion::TabsToSpaces), "ab  x   y");
        // A letter of two bytes is one column wide.
        assert_eq!(tabs("å\tx", TabConversion::TabsToSpaces), "å   x");
        assert_eq!(tabs("\ta\r\n\t\tb", TabConversion::TabsToSpaces), "    a\r\n        b");
        assert!(!convert_tabs(b"no tabs here", 4, TabConversion::TabsToSpaces, 0, 0).changed);
        assert_eq!(String::from_utf8(convert_tabs(b"\tx", 8, TabConversion::TabsToSpaces, 0, 0).text).unwrap(), "        x");
    }

    #[test]
    fn spaces_become_tabs_where_they_reach_a_tab_stop() {
        assert_eq!(tabs("    x", TabConversion::SpacesToTabsAll), "\tx");
        assert_eq!(tabs("        x", TabConversion::SpacesToTabsAll), "\t\tx");
        assert_eq!(tabs("  x", TabConversion::SpacesToTabsAll), "  x");
        assert_eq!(tabs("x y", TabConversion::SpacesToTabsAll), "x y");
        assert_eq!(tabs("ab  cd", TabConversion::SpacesToTabsAll), "ab\tcd");
        assert_eq!(tabs("a   b", TabConversion::SpacesToTabsAll), "a\tb");
        // Spaces in front of a tab are swallowed by it.
        assert_eq!(tabs("  \tx", TabConversion::SpacesToTabsAll), "\tx");
        // One space at a tab stop only becomes a tab when white space follows.
        assert_eq!(tabs("abc d", TabConversion::SpacesToTabsAll), "abc d");
        assert_eq!(tabs("abc  d", TabConversion::SpacesToTabsAll), "abc\t d");
        // Everywhere in the line, or only in the white space it starts with.
        assert_eq!(tabs("    a    b", TabConversion::SpacesToTabsAll), "\ta\t b");
        assert_eq!(tabs("    a    b", TabConversion::SpacesToTabsLeading), "\ta    b");
        assert_eq!(tabs("    a\n      b", TabConversion::SpacesToTabsLeading), "\ta\n\t  b");
    }

    #[test]
    fn the_caret_follows_a_tab_conversion() {
        // After the tab and the "x": four spaces and the "x" later.
        let spaces = convert_tabs(b"\txy", 4, TabConversion::TabsToSpaces, 0, 2);
        assert_eq!((spaces.text.as_slice(), spaces.caret_offset), (&b"    xy"[..], 5));
        let back = convert_tabs(b"    xy", 4, TabConversion::SpacesToTabsAll, 0, 5);
        assert_eq!((back.text.as_slice(), back.caret_offset), (&b"\txy"[..], 2));
        // On another line of the block, and on a line that does not change.
        let second = convert_tabs(b"\ta\n\tb", 4, TabConversion::TabsToSpaces, 1, 1);
        assert_eq!(second.caret_offset, 4);
        let untouched = convert_tabs(b"abc\n\tb", 4, TabConversion::TabsToSpaces, 0, 2);
        assert_eq!(untouched.caret_offset, 2);
    }

    fn symbols(line: &str, start: &str, end: &str) -> CommentSymbols {
        CommentSymbols {
            line: line.to_owned(),
            start: start.to_owned(),
            end: end.to_owned(),
            space_after_line_symbol: true,
            at_line_start: false,
            empty_lines_too: false,
        }
    }

    /// Runs a comment command with everything selected; returns the text and the selection.
    fn commented(text: &str, mode: CommentMode, symbols: &CommentSymbols, wrap: bool) -> (String, usize, usize) {
        let outcome = comment_lines(text.as_bytes(), 0, text.len(), mode, symbols, wrap);
        (String::from_utf8(outcome.text).unwrap(), outcome.selection_start, outcome.selection_end)
    }

    #[test]
    fn commenting_lines_with_the_line_symbol() {
        let cpp = symbols("//", "/*", "*/");
        // After the indent, with a space, and not on empty lines.
        let text = "int a;\n  int b;\n\nint c;";
        let (once, start, end) = commented(text, CommentMode::Toggle, &cpp, false);
        assert_eq!(once, "// int a;\n  // int b;\n\n// int c;");
        assert_eq!((start, end), (3, once.len()));
        // Toggling again takes the comments away, and the selection is where it was.
        let outcome = comment_lines(once.as_bytes(), start, end, CommentMode::Toggle, &cpp, false);
        assert_eq!((outcome.text.as_slice(), outcome.selection_start, outcome.selection_end), (text.as_bytes(), 0, text.len()));
        assert_eq!(outcome.uncommented, 3);

        // Toggle works line by line; Comment and Uncomment do one thing to all.
        assert_eq!(commented("// a\nb", CommentMode::Toggle, &cpp, false).0, "a\n// b");
        assert_eq!(commented("// a\nb", CommentMode::Comment, &cpp, false).0, "// // a\n// b");
        assert_eq!(commented("// a\nb", CommentMode::Uncomment, &cpp, false).0, "a\nb");
        // A comment without the space is one too.
        assert_eq!(commented("//a\n//  b", CommentMode::Uncomment, &cpp, false).0, "a\n b");
        let nothing = comment_lines(b"a\nb", 0, 3, CommentMode::Uncomment, &cpp, false);
        assert!(!nothing.changed && nothing.uncommented == 0);
    }

    #[test]
    fn the_selection_follows_a_comment() {
        let cpp = symbols("//", "", "");
        // A caret inside the text moves along with it.
        let caret = comment_lines(b"abc", 2, 2, CommentMode::Comment, &cpp, false);
        assert_eq!((caret.text.as_slice(), caret.selection_start, caret.selection_end), (&b"// abc"[..], 5, 5));
        // A caret in the indent stays where it is.
        let indent = comment_lines(b"    abc", 1, 1, CommentMode::Comment, &cpp, false);
        assert_eq!((indent.text.as_slice(), indent.selection_start, indent.selection_end), (&b"    // abc"[..], 1, 1));
        // A caret inside the symbol that goes away lands where the text now starts.
        let inside = comment_lines(b"  // abc", 3, 3, CommentMode::Uncomment, &cpp, false);
        assert_eq!((inside.text.as_slice(), inside.selection_start, inside.selection_end), (&b"  abc"[..], 2, 2));
        // The end of a selection that lies past the block, on the next line, moves by all that was added.
        let lines = comment_lines(b"a\nb", 0, 4, CommentMode::Comment, &cpp, false);
        assert_eq!((lines.text.as_slice(), lines.selection_start, lines.selection_end), (&b"// a\n// b"[..], 3, 10));
    }

    #[test]
    fn symbols_are_matched_whatever_their_case() {
        let batch = symbols("REM", "", "");
        assert_eq!(commented("echo hi", CommentMode::Comment, &batch, false).0, "REM echo hi");
        assert_eq!(commented("rem echo hi\nRem two", CommentMode::Uncomment, &batch, false).0, "echo hi\ntwo");
    }

    #[test]
    fn commenting_lines_with_start_and_end_symbols() {
        let html = symbols("", "<!--", "-->");
        let (once, start, end) = commented("<p>a</p>\n  <br>", CommentMode::Toggle, &html, true);
        assert_eq!(once, "<!-- <p>a</p> -->\n  <!-- <br> -->");
        assert_eq!((start, end), (5, once.len() - 4));
        let outcome = comment_lines(once.as_bytes(), start, end, CommentMode::Toggle, &html, true);
        assert_eq!((outcome.text.as_slice(), outcome.selection_start, outcome.selection_end), (&b"<p>a</p>\n  <br>"[..], 0, 15));
        // Without the spaces, and symbols that would share characters are no comment.
        assert_eq!(commented("<!--x-->", CommentMode::Uncomment, &html, true).0, "x");
        let css = symbols("", "/*", "*/");
        assert_eq!(commented("/**/", CommentMode::Uncomment, &css, true).0, "");
        assert!(!comment_lines(b"/*/", 0, 3, CommentMode::Uncomment, &css, true).changed);
    }

    #[test]
    fn languages_with_their_own_comment_rules() {
        // Baan C: in the first column, no space, and on empty lines too.
        let baan = CommentSymbols { space_after_line_symbol: false, at_line_start: true, empty_lines_too: true, ..symbols("|", "", "") };
        assert_eq!(commented("  x\n\ny", CommentMode::Comment, &baan, false).0, "|  x\n|\n|y");
        assert_eq!(commented("|  x\n|\n|y", CommentMode::Uncomment, &baan, false).0, "  x\n\ny");
        // Fortran 77: in the first column.
        let fortran = CommentSymbols { at_line_start: true, ..symbols("C", "", "") };
        assert_eq!(commented("      X = 1", CommentMode::Comment, &fortran, false).0, "C       X = 1");
    }

    #[test]
    fn date_and_time_pictures() {
        assert_eq!(format_date_time("yyyy-MM-dd HH:mm:ss", 2026, 12, 6, 5, 4, 9), "2026-12-06 05:04:09");
        assert_eq!(format_date_time("d.M.yy H:m:s", 2026, 12, 6, 5, 4, 9), "6.12.26 5:4:9");
        assert_eq!(format_date_time("hh:mm tt", 2026, 1, 1, 0, 30, 0), "12:30 AM");
        assert_eq!(format_date_time("h:mm t", 2026, 1, 1, 13, 5, 0), "1:05 P");
        assert_eq!(format_date_time("'day' dd 'o''clock' HH", 2026, 1, 9, 7, 0, 0), "day 09 o'clock 07");
        assert_eq!(format_date_time("", 2026, 1, 1, 0, 0, 0), "");
    }
}
