//! Status bar texts, following Notepad++'s wording and counting rules.

use crate::ffi::{EditorStatus, EolMode, SelectionRange, StatusBarTexts};

/// With more selections than this, the selected-line count is not computed
/// and "..." is shown instead (Notepad++ uses the same limit).
const MAX_SELECTIONS_FOR_LINE_COUNT: usize = 99;

pub fn status_bar_texts(status: &EditorStatus, selections: &[SelectionRange]) -> StatusBarTexts {
    StatusBarTexts {
        // Languages and other encodings do not exist yet, so these two are fixed.
        document_type: "Normal text file".to_owned(),
        encoding: "UTF-8".to_owned(),
        document_size: format!(
            "length: {}    lines: {}",
            group_thousands(status.length),
            group_thousands(status.line_count)
        ),
        position: format!(
            "Ln: {}    Col: {}    {}",
            group_thousands(status.caret_line + 1),
            group_thousands(status.caret_column + 1),
            selection_text(status, selections)
        ),
        eol_format: eol_text(status.eol_mode).to_owned(),
        typing_mode: if status.overtype { "OVR" } else { "INS" }.to_owned(),
    }
}

fn eol_text(mode: EolMode) -> &'static str {
    match mode {
        EolMode::Windows => "Windows (CR LF)",
        EolMode::Macintosh => "Macintosh (CR)",
        _ => "Unix (LF)",
    }
}

fn selection_text(status: &EditorStatus, selections: &[SelectionRange]) -> String {
    let total_chars: usize = selections.iter().map(|range| range.char_count).sum();

    match selections {
        [] => format!("Pos: {}", group_thousands(status.caret_position + 1)),
        [only] if only.char_count == 0 => {
            format!("Pos: {}", group_thousands(status.caret_position + 1))
        }
        [only] => {
            let (first, last) = lines_touched(only);
            format!(
                "Sel: {} | {}",
                group_thousands(total_chars),
                group_thousands(last - first + 1)
            )
        }
        _ if status.rectangular_selection => {
            // Rows x widest row, then the total: "=" when every row has the
            // same width, "->" when the rows differ.
            let widest = selections.iter().map(|range| range.char_count).max().unwrap_or(0);
            let same_width = selections.iter().all(|range| range.char_count == widest);
            format!(
                "Sel: {}x{}{}{}",
                group_thousands(selections.len()),
                group_thousands(widest),
                if same_width { " = " } else { " -> " },
                group_thousands(total_chars)
            )
        }
        _ => {
            let lines = if selections.len() <= MAX_SELECTIONS_FOR_LINE_COUNT {
                group_thousands(distinct_lines_touched(selections))
            } else {
                "...".to_owned()
            };
            format!(
                "Sel {} : {} | {}",
                group_thousands(selections.len()),
                group_thousands(total_chars),
                lines
            )
        }
    }
}

/// First and last line a range covers. A range that ends right at the start of
/// a line selected only the line ending before it, so that line is not counted.
fn lines_touched(range: &SelectionRange) -> (usize, usize) {
    if range.first_line != range.last_line && range.ends_at_line_start {
        (range.first_line, range.last_line - 1)
    } else {
        (range.first_line, range.last_line)
    }
}

/// Number of lines covered by several ranges, counting a line once when one
/// range ends on the line where the next one starts.
fn distinct_lines_touched(selections: &[SelectionRange]) -> usize {
    let mut ranges: Vec<(usize, usize)> = selections.iter().map(lines_touched).collect();
    ranges.sort_unstable();

    let mut count = 0;
    let mut previous_last = None;
    for (first, last) in ranges {
        count += last - first;
        if previous_last != Some(first) {
            count += 1;
        }
        previous_last = Some(last);
    }
    count
}

/// Formats a number with a comma between groups of three digits: 5584 -> "5,584".
fn group_thousands(value: usize) -> String {
    let digits = value.to_string();
    let mut grouped = String::with_capacity(digits.len() + digits.len() / 3);
    for (index, digit) in digits.chars().enumerate() {
        if index > 0 && (digits.len() - index) % 3 == 0 {
            grouped.push(',');
        }
        grouped.push(digit);
    }
    grouped
}

#[cfg(test)]
mod tests {
    use super::*;

    fn status() -> EditorStatus {
        EditorStatus {
            length: 0,
            line_count: 1,
            caret_position: 0,
            caret_line: 0,
            caret_column: 0,
            rectangular_selection: false,
            eol_mode: EolMode::Unix,
            overtype: false,
        }
    }

    fn range(char_count: usize, first_line: usize, last_line: usize, ends_at_line_start: bool) -> SelectionRange {
        SelectionRange { char_count, first_line, last_line, ends_at_line_start }
    }

    #[test]
    fn groups_digits_in_threes() {
        assert_eq!(group_thousands(0), "0");
        assert_eq!(group_thousands(999), "999");
        assert_eq!(group_thousands(1000), "1,000");
        assert_eq!(group_thousands(5584), "5,584");
        assert_eq!(group_thousands(1234567), "1,234,567");
    }

    #[test]
    fn empty_document() {
        let texts = status_bar_texts(&status(), &[range(0, 0, 0, false)]);
        assert_eq!(texts.document_type, "Normal text file");
        assert_eq!(texts.document_size, "length: 0    lines: 1");
        assert_eq!(texts.position, "Ln: 1    Col: 1    Pos: 1");
        assert_eq!(texts.eol_format, "Unix (LF)");
        assert_eq!(texts.encoding, "UTF-8");
        assert_eq!(texts.typing_mode, "INS");
    }

    #[test]
    fn whole_document_selected_matches_notepad_plus_plus() {
        // 110 lines ending in a line break, everything selected, caret at the start.
        let editor = EditorStatus { length: 5584, line_count: 110, ..status() };
        let texts = status_bar_texts(&editor, &[range(5584, 0, 109, true)]);
        assert_eq!(texts.document_size, "length: 5,584    lines: 110");
        assert_eq!(texts.position, "Ln: 1    Col: 1    Sel: 5,584 | 109");
    }

    #[test]
    fn caret_position_is_one_based() {
        let editor = EditorStatus { caret_position: 943, caret_line: 2, caret_column: 0, ..status() };
        let texts = status_bar_texts(&editor, &[range(0, 2, 2, false)]);
        assert_eq!(texts.position, "Ln: 3    Col: 1    Pos: 944");
    }

    #[test]
    fn selection_within_one_line_counts_one_line() {
        let texts = status_bar_texts(&status(), &[range(5, 3, 3, false)]);
        assert_eq!(texts.position, "Ln: 1    Col: 1    Sel: 5 | 1");
    }

    #[test]
    fn selection_ending_mid_line_counts_that_line() {
        let texts = status_bar_texts(&status(), &[range(40, 2, 4, false)]);
        assert_eq!(texts.position, "Ln: 1    Col: 1    Sel: 40 | 3");
    }

    #[test]
    fn rectangular_selection_with_equal_rows() {
        let editor = EditorStatus { rectangular_selection: true, ..status() };
        let rows = [range(4, 0, 0, false), range(4, 1, 1, false), range(4, 2, 2, false)];
        assert_eq!(status_bar_texts(&editor, &rows).position, "Ln: 1    Col: 1    Sel: 3x4 = 12");
    }

    #[test]
    fn rectangular_selection_with_uneven_rows() {
        let editor = EditorStatus { rectangular_selection: true, ..status() };
        let rows = [range(4, 0, 0, false), range(2, 1, 1, false)];
        assert_eq!(status_bar_texts(&editor, &rows).position, "Ln: 1    Col: 1    Sel: 2x4 -> 6");
    }

    #[test]
    fn multiple_selections_count_a_shared_line_once() {
        // Given out of order; the first ends on line 5 where the second starts.
        let ranges = [range(10, 5, 7, false), range(20, 2, 5, false)];
        assert_eq!(status_bar_texts(&status(), &ranges).position, "Ln: 1    Col: 1    Sel 2 : 30 | 6");
    }

    #[test]
    fn too_many_selections_skip_the_line_count() {
        let ranges: Vec<SelectionRange> = (0..100).map(|line| range(1, line, line, false)).collect();
        assert_eq!(status_bar_texts(&status(), &ranges).position, "Ln: 1    Col: 1    Sel 100 : 100 | ...");
    }

    #[test]
    fn line_endings_and_typing_mode() {
        let windows = EditorStatus { eol_mode: EolMode::Windows, overtype: true, ..status() };
        let texts = status_bar_texts(&windows, &[range(0, 0, 0, false)]);
        assert_eq!(texts.eol_format, "Windows (CR LF)");
        assert_eq!(texts.typing_mode, "OVR");

        let macintosh = EditorStatus { eol_mode: EolMode::Macintosh, ..status() };
        assert_eq!(status_bar_texts(&macintosh, &[range(0, 0, 0, false)]).eol_format, "Macintosh (CR)");
    }
}
