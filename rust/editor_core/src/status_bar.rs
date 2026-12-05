//! Status bar texts, following Notepad++'s wording and counting rules.

use crate::ffi::{EditorStatus, EolMode, SelectionRange, StatusBarTexts};
use crate::files::encoding_name;
use crate::languages::language_description;

/// With more selections than this, the selected-line count is not computed
/// and "..." is shown instead (Notepad++ uses the same limit).
const MAX_SELECTIONS_FOR_LINE_COUNT: usize = 99;

/// Whether `status_bar_texts` looks at the line fields of the selection
/// ranges. It does not for a column selection, nor for more selections than it
/// counts lines for, and the caller can then skip working them out.
pub fn selection_lines_matter(selection_count: usize, rectangular_selection: bool) -> bool {
    selection_count <= 1 || (!rectangular_selection && selection_count <= MAX_SELECTIONS_FOR_LINE_COUNT)
}

pub fn status_bar_texts(status: &EditorStatus, selections: &[SelectionRange]) -> StatusBarTexts {
    StatusBarTexts {
        document_type: language_description(status.language),
        encoding: encoding_name(status.encoding).to_owned(),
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
        // Notepad++ uses this form for any single selection, also a
        // one-row column selection.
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
/// The lines are put in order first: a panic here would abort the whole app.
fn lines_touched(range: &SelectionRange) -> (usize, usize) {
    let first = range.first_line.min(range.last_line);
    let last = range.first_line.max(range.last_line);
    if first != last && range.ends_at_line_start { (first, last - 1) } else { (first, last) }
}

/// Number of distinct lines covered by several ranges: a line that two ranges
/// share, or that lies inside both, is counted once.
fn distinct_lines_touched(selections: &[SelectionRange]) -> usize {
    let mut ranges: Vec<(usize, usize)> = selections.iter().map(lines_touched).collect();
    ranges.sort_unstable();

    let mut count = 0;
    let mut counted_through: Option<usize> = None;
    for (first, last) in ranges {
        let start = match counted_through {
            Some(line) if first <= line => line + 1,
            _ => first,
        };
        if last >= start {
            count += last - start + 1;
        }
        counted_through = Some(counted_through.map_or(last, |line| line.max(last)));
    }
    count
}

/// Widths for the status bar panels in a bar `available` pixels wide.
///
/// `preferred` and `content` hold, for each panel after the document type, the
/// width Notepad++ gives it and the width its current text needs. The result
/// is the document type panel, those panels in order, and the empty strip at
/// the right end (`tail`); the widths always add up to `available`.
///
/// A panel is as wide as Notepad++ makes it, or wider if its text needs more.
/// When the bar is too narrow for that, space is given up in this order: the
/// document type panel, the empty strip, then the unused room inside the
/// panels. Only when the texts themselves no longer fit are they cut short.
pub fn status_bar_panel_widths(available: u32, preferred: &[u32], content: &[u32], tail: u32) -> Vec<u32> {
    let content_of = |index: usize| content.get(index).copied().unwrap_or(0);
    let mut panels: Vec<u32> = preferred.iter().enumerate().map(|(index, width)| (*width).max(content_of(index))).collect();
    let wanted: u32 = panels.iter().sum();

    let (document_type, tail) = if wanted.saturating_add(tail) <= available {
        (available - wanted - tail, tail)
    } else {
        (0, available.saturating_sub(wanted))
    };

    if wanted > available {
        let needed: Vec<u32> = (0..panels.len()).map(content_of).collect();
        let needed_total: u32 = needed.iter().sum();
        if needed_total <= available {
            // Take the shortfall from the unused room, in proportion to how much each panel has.
            let spare: Vec<u32> = panels.iter().zip(&needed).map(|(width, need)| width - need).collect();
            let taken = share_out(wanted - available, &spare);
            for (width, cut) in panels.iter_mut().zip(taken) {
                *width -= cut;
            }
        } else {
            panels = share_out(available, &needed);
        }
    }

    let mut widths = Vec::with_capacity(panels.len() + 2);
    widths.push(document_type);
    widths.extend(panels);
    widths.push(tail);
    widths
}

/// Splits `amount` between the entries in proportion to `weights`, in whole
/// numbers that add up to exactly `amount` (to 0 if all weights are 0). No
/// entry gets more than its weight when `amount` is at most the weights' sum.
fn share_out(amount: u32, weights: &[u32]) -> Vec<u32> {
    let total: u64 = weights.iter().map(|weight| u64::from(*weight)).sum();
    if total == 0 {
        return vec![0; weights.len()];
    }
    let mut shares = Vec::with_capacity(weights.len());
    let mut weight_so_far: u64 = 0;
    let mut given: u64 = 0;
    for weight in weights {
        weight_so_far += u64::from(*weight);
        // Rounding the running total keeps the sum exact.
        let through_here = u64::from(amount) * weight_so_far / total;
        shares.push((through_here - given) as u32);
        given = through_here;
    }
    shares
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
    use crate::ffi::FileEncoding;

    fn status() -> EditorStatus {
        EditorStatus {
            length: 0,
            line_count: 1,
            caret_position: 0,
            caret_line: 0,
            caret_column: 0,
            rectangular_selection: false,
            eol_mode: EolMode::Unix,
            encoding: FileEncoding::Utf8,
            language: crate::languages::NORMAL_TEXT,
            overtype: false,
        }
    }

    #[test]
    fn document_type_panel_names_the_language() {
        assert_eq!(status_bar_texts(&status(), &[]).document_type, "Normal text file");
        let sql = EditorStatus { language: crate::menu_data::id::IDM_LANG_SQL, ..status() };
        assert_eq!(status_bar_texts(&sql, &[]).document_type, "Structured Query Language file");
    }

    #[test]
    fn encoding_panel_names_the_file_encoding() {
        let ansi = EditorStatus { encoding: FileEncoding::Ansi, ..status() };
        assert_eq!(status_bar_texts(&ansi, &[range(0, 0, 0, false)]).encoding, "ANSI");
        let utf16 = EditorStatus { encoding: FileEncoding::Utf16LeBom, ..status() };
        assert_eq!(status_bar_texts(&utf16, &[range(0, 0, 0, false)]).encoding, "UTF-16 LE BOM");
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
    fn overlapping_and_nested_line_ranges_are_counted_once() {
        assert_eq!(distinct_lines_touched(&[range(1, 1, 5, false), range(1, 2, 3, false)]), 5);
        assert_eq!(distinct_lines_touched(&[range(1, 1, 3, false), range(1, 2, 6, false)]), 6);
        assert_eq!(distinct_lines_touched(&[range(1, 4, 4, false), range(1, 4, 4, false), range(1, 9, 9, false)]), 2);
    }

    #[test]
    fn reversed_line_numbers_do_not_panic() {
        let texts = status_bar_texts(&status(), &[range(7, 5, 2, false)]);
        assert_eq!(texts.position, "Ln: 1    Col: 1    Sel: 7 | 4");
        assert_eq!(distinct_lines_touched(&[range(1, 5, 2, true), range(1, 9, 8, false)]), 5);
    }

    // Panels after the document type: size, position, line endings, encoding, typing mode.
    const PREFERRED: [u32; 5] = [220, 260, 110, 120, 45];
    const CONTENT: [u32; 5] = [150, 190, 70, 50, 35];
    const TAIL: u32 = 20;

    #[test]
    fn wide_bar_uses_notepad_plus_plus_widths() {
        assert_eq!(status_bar_panel_widths(1260, &PREFERRED, &CONTENT, TAIL), [485, 220, 260, 110, 120, 45, 20]);
    }

    #[test]
    fn a_panel_grows_when_its_text_needs_more_room() {
        let content = [150, 300, 70, 50, 35];
        assert_eq!(status_bar_panel_widths(1260, &PREFERRED, &content, TAIL), [445, 220, 300, 110, 120, 45, 20]);
    }

    #[test]
    fn narrow_bar_gives_up_the_document_type_and_the_end_strip_first() {
        assert_eq!(status_bar_panel_widths(765, &PREFERRED, &CONTENT, TAIL), [0, 220, 260, 110, 120, 45, 10]);
        assert_eq!(status_bar_panel_widths(755, &PREFERRED, &CONTENT, TAIL), [0, 220, 260, 110, 120, 45, 0]);
    }

    #[test]
    fn narrower_bar_shrinks_unused_room_but_keeps_every_text_whole() {
        let widths = status_bar_panel_widths(600, &PREFERRED, &CONTENT, TAIL);
        assert_eq!(widths.iter().sum::<u32>(), 600);
        assert_eq!((widths[0], widths[6]), (0, 0));
        for (width, needed) in widths[1..6].iter().zip(CONTENT) {
            assert!(*width >= needed, "{widths:?}");
        }
        // Exactly enough room for the texts: every panel is as wide as its text.
        assert_eq!(status_bar_panel_widths(495, &PREFERRED, &CONTENT, TAIL), [0, 150, 190, 70, 50, 35, 0]);
    }

    #[test]
    fn bar_too_narrow_for_the_texts_cuts_them_in_proportion() {
        let widths = status_bar_panel_widths(99, &PREFERRED, &CONTENT, TAIL);
        assert_eq!(widths.iter().sum::<u32>(), 99);
        assert_eq!(widths, [0, 30, 38, 14, 10, 7, 0]);
        assert_eq!(status_bar_panel_widths(0, &PREFERRED, &CONTENT, TAIL), [0, 0, 0, 0, 0, 0, 0]);
    }

    #[test]
    fn line_fields_are_only_needed_where_lines_are_counted() {
        assert!(selection_lines_matter(1, false));
        assert!(selection_lines_matter(1, true));
        assert!(selection_lines_matter(99, false));
        assert!(!selection_lines_matter(100, false));
        assert!(!selection_lines_matter(3, true));
        // The texts are the same whether or not the caller filled the fields in.
        let editor = EditorStatus { rectangular_selection: true, ..status() };
        let with_lines = [range(4, 0, 0, false), range(4, 1, 1, false)];
        let without_lines = [range(4, 0, 0, false), range(4, 0, 0, false)];
        assert_eq!(status_bar_texts(&editor, &with_lines).position, status_bar_texts(&editor, &without_lines).position);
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
