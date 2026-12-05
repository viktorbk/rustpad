//! Reading and writing file contents: character encodings and line endings.
//!
//! The editor always works on UTF-8. A file is converted to UTF-8 when it is
//! opened and back to its own encoding when it is saved, the way Notepad++
//! treats files.

use crate::ffi::{DecodedFile, EolMode, FileEncoding};

const UTF8_BOM: [u8; 3] = [0xEF, 0xBB, 0xBF];
const UTF16_LE_BOM: [u8; 2] = [0xFF, 0xFE];
const UTF16_BE_BOM: [u8; 2] = [0xFE, 0xFF];

/// Windows-1252 code points for the bytes 0x80..=0x9F; every other byte maps
/// to the code point of the same number. The five bytes Windows-1252 leaves
/// undefined map to the matching C1 control characters, as Windows does.
const WINDOWS_1252_HIGH: [char; 32] = [
    '\u{20AC}', '\u{0081}', '\u{201A}', '\u{0192}', '\u{201E}', '\u{2026}', '\u{2020}', '\u{2021}',
    '\u{02C6}', '\u{2030}', '\u{0160}', '\u{2039}', '\u{0152}', '\u{008D}', '\u{017D}', '\u{008F}',
    '\u{0090}', '\u{2018}', '\u{2019}', '\u{201C}', '\u{201D}', '\u{2022}', '\u{2013}', '\u{2014}',
    '\u{02DC}', '\u{2122}', '\u{0161}', '\u{203A}', '\u{0153}', '\u{009D}', '\u{017E}', '\u{0178}',
];

/// Works out a file's encoding and returns its text as UTF-8.
///
/// A byte order mark decides when there is one. Without it the file is UTF-8
/// if its bytes are valid UTF-8 (plain ASCII included), and ANSI
/// (Windows-1252) otherwise.
pub fn decode_file(bytes: &[u8]) -> DecodedFile {
    let (encoding, text) = if let Some(rest) = bytes.strip_prefix(&UTF8_BOM) {
        (FileEncoding::Utf8Bom, rest.to_vec())
    } else if let Some(rest) = bytes.strip_prefix(&UTF16_LE_BOM) {
        (FileEncoding::Utf16LeBom, utf16_to_utf8(rest, u16::from_le_bytes))
    } else if let Some(rest) = bytes.strip_prefix(&UTF16_BE_BOM) {
        (FileEncoding::Utf16BeBom, utf16_to_utf8(rest, u16::from_be_bytes))
    } else if std::str::from_utf8(bytes).is_ok() {
        (FileEncoding::Utf8, bytes.to_vec())
    } else {
        (FileEncoding::Ansi, bytes.iter().map(|byte| windows_1252_to_char(*byte)).collect::<String>().into_bytes())
    };

    let eol = detect_eol(&text);
    DecodedFile { text, encoding, has_line_ending: eol.is_some(), eol: eol.unwrap_or(EolMode::Unix) }
}

/// Converts the editor's UTF-8 text to the bytes of a file in `encoding`.
/// Characters ANSI cannot represent are written as `?`.
pub fn encode_file(text: &[u8], encoding: FileEncoding) -> Vec<u8> {
    match encoding {
        FileEncoding::Utf8Bom => [&UTF8_BOM[..], text].concat(),
        FileEncoding::Utf16LeBom => utf8_to_utf16(text, &UTF16_LE_BOM, u16::to_le_bytes),
        FileEncoding::Utf16BeBom => utf8_to_utf16(text, &UTF16_BE_BOM, u16::to_be_bytes),
        FileEncoding::Ansi => String::from_utf8_lossy(text).chars().map(char_to_windows_1252).collect(),
        _ => text.to_vec(),
    }
}

/// The encoding's name as the status bar shows it.
pub fn encoding_name(encoding: FileEncoding) -> &'static str {
    match encoding {
        FileEncoding::Utf8Bom => "UTF-8-BOM",
        FileEncoding::Utf16BeBom => "UTF-16 BE BOM",
        FileEncoding::Utf16LeBom => "UTF-16 LE BOM",
        FileEncoding::Ansi => "ANSI",
        _ => "UTF-8",
    }
}

/// The kind of the first line ending in the text, as Notepad++ decides it.
fn detect_eol(text: &[u8]) -> Option<EolMode> {
    let position = text.iter().position(|byte| *byte == b'\r' || *byte == b'\n')?;
    Some(match (text[position], text.get(position + 1)) {
        (b'\r', Some(b'\n')) => EolMode::Windows,
        (b'\r', _) => EolMode::Macintosh,
        _ => EolMode::Unix,
    })
}

fn utf16_to_utf8(bytes: &[u8], unit: fn([u8; 2]) -> u16) -> Vec<u8> {
    // An odd trailing byte cannot be part of a character and is dropped.
    let units = bytes.chunks_exact(2).map(|pair| unit([pair[0], pair[1]]));
    char::decode_utf16(units).map(|decoded| decoded.unwrap_or(char::REPLACEMENT_CHARACTER)).collect::<String>().into_bytes()
}

fn utf8_to_utf16(text: &[u8], bom: &[u8], bytes_of: fn(u16) -> [u8; 2]) -> Vec<u8> {
    let mut encoded = bom.to_vec();
    for unit in String::from_utf8_lossy(text).encode_utf16() {
        encoded.extend_from_slice(&bytes_of(unit));
    }
    encoded
}

fn windows_1252_to_char(byte: u8) -> char {
    match byte {
        0x80..=0x9F => WINDOWS_1252_HIGH[usize::from(byte - 0x80)],
        _ => char::from(byte),
    }
}

fn char_to_windows_1252(character: char) -> u8 {
    let code = u32::from(character);
    if code < 0x80 || (0xA0..=0xFF).contains(&code) {
        return code as u8;
    }
    match WINDOWS_1252_HIGH.iter().position(|high| *high == character) {
        Some(index) => 0x80 + index as u8,
        None => b'?',
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn decoded(bytes: &[u8]) -> (FileEncoding, String) {
        let file = decode_file(bytes);
        (file.encoding, String::from_utf8(file.text).unwrap())
    }

    #[test]
    fn plain_ascii_and_valid_utf8_are_utf8() {
        assert_eq!(decoded(b"SELECT 1;"), (FileEncoding::Utf8, "SELECT 1;".to_owned()));
        assert_eq!(decoded("blåbær".as_bytes()), (FileEncoding::Utf8, "blåbær".to_owned()));
        assert_eq!(decoded(b""), (FileEncoding::Utf8, String::new()));
    }

    #[test]
    fn utf8_byte_order_mark_is_recognised_and_removed() {
        assert_eq!(decoded(b"\xEF\xBB\xBFhei"), (FileEncoding::Utf8Bom, "hei".to_owned()));
    }

    #[test]
    fn utf16_with_byte_order_mark_is_converted() {
        assert_eq!(decoded(b"\xFF\xFEh\x00\xE5\x00"), (FileEncoding::Utf16LeBom, "hå".to_owned()));
        assert_eq!(decoded(b"\xFE\xFF\x00h\x00\xE5"), (FileEncoding::Utf16BeBom, "hå".to_owned()));
        // A character outside the basic plane takes two UTF-16 units.
        assert_eq!(decoded(b"\xFF\xFE\x3D\xD8\x00\xDE"), (FileEncoding::Utf16LeBom, "😀".to_owned()));
    }

    #[test]
    fn bytes_that_are_not_utf8_are_read_as_ansi() {
        // "blåbær 5€" in Windows-1252.
        assert_eq!(decoded(b"bl\xE5b\xE6r 5\x80"), (FileEncoding::Ansi, "blåbær 5€".to_owned()));
    }

    #[test]
    fn every_encoding_survives_open_and_save_unchanged() {
        let originals: [&[u8]; 6] = [
            b"plain ascii\r\nsecond line\r\n",
            "utf-8: blåbær €\n".as_bytes(),
            b"\xEF\xBB\xBFwith mark\n",
            b"\xFF\xFEh\x00\xE5\x00\r\x00\n\x00",
            b"\xFE\xFF\x00h\x00\xE5\x00\n",
            b"ansi: bl\xE5b\xE6r \x80 \x93quoted\x94\r\n",
        ];
        for original in originals {
            let file = decode_file(original);
            assert_eq!(encode_file(&file.text, file.encoding), original);
        }
    }

    #[test]
    fn all_256_ansi_bytes_survive_open_and_save() {
        // 0xFF first keeps the bytes from being mistaken for valid UTF-8.
        let original: Vec<u8> = std::iter::once(0xFF).chain(0..=0xFF).collect();
        let file = decode_file(&original);
        assert_eq!(file.encoding, FileEncoding::Ansi);
        assert_eq!(encode_file(&file.text, file.encoding), original);
    }

    #[test]
    fn characters_ansi_cannot_hold_become_question_marks() {
        assert_eq!(encode_file("a→b ✓".as_bytes(), FileEncoding::Ansi), b"a?b ?");
    }

    #[test]
    fn line_ending_is_taken_from_the_first_one() {
        assert!(decode_file(b"a\r\nb\nc").eol == EolMode::Windows);
        assert!(decode_file(b"a\nb\r\nc").eol == EolMode::Unix);
        assert!(decode_file(b"a\rb").eol == EolMode::Macintosh);
        assert!(decode_file(b"a\r").eol == EolMode::Macintosh);
        // UTF-16 text is examined after conversion.
        assert!(decode_file(b"\xFF\xFEa\x00\r\x00\n\x00").eol == EolMode::Windows);
    }

    #[test]
    fn text_without_line_endings_says_so() {
        let file = decode_file(b"one line");
        assert!(!file.has_line_ending);
        assert!(decode_file(b"two\nlines").has_line_ending);
    }

    #[test]
    fn encoding_names_match_the_status_bar() {
        assert_eq!(encoding_name(FileEncoding::Utf8), "UTF-8");
        assert_eq!(encoding_name(FileEncoding::Utf8Bom), "UTF-8-BOM");
        assert_eq!(encoding_name(FileEncoding::Utf16BeBom), "UTF-16 BE BOM");
        assert_eq!(encoding_name(FileEncoding::Utf16LeBom), "UTF-16 LE BOM");
        assert_eq!(encoding_name(FileEncoding::Ansi), "ANSI");
    }
}
