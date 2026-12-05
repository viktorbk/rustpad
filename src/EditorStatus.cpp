#include "EditorStatus.h"

#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <cstdint>
#include <vector>

namespace {

editor_core::EolMode eolMode(sptr_t scintillaEolMode)
{
    switch (scintillaEolMode) {
    case SC_EOL_CRLF:
        return editor_core::EolMode::Windows;
    case SC_EOL_CR:
        return editor_core::EolMode::Macintosh;
    default:
        return editor_core::EolMode::Unix;
    }
}

std::size_t toSize(sptr_t value)
{
    return value > 0 ? static_cast<std::size_t>(value) : 0;
}

} // namespace

editor_core::StatusBarTexts statusBarTexts(const ScintillaEditBase &editor, editor_core::FileEncoding encoding,
                                           int language)
{
    const sptr_t caret = editor.send(SCI_GETCURRENTPOS);

    editor_core::EditorStatus status;
    status.length = toSize(editor.send(SCI_GETLENGTH));
    status.line_count = toSize(editor.send(SCI_GETLINECOUNT));
    status.caret_position = toSize(caret);
    status.caret_line = toSize(editor.send(SCI_LINEFROMPOSITION, caret));
    status.caret_column = toSize(editor.send(SCI_GETCOLUMN, caret));
    status.rectangular_selection = editor.send(SCI_SELECTIONISRECTANGLE) != 0;
    status.eol_mode = eolMode(editor.send(SCI_GETEOLMODE));
    status.encoding = encoding;
    status.language = static_cast<std::uint32_t>(language);
    status.overtype = editor.send(SCI_GETOVERTYPE) != 0;

    const sptr_t selectionCount = editor.send(SCI_GETSELECTIONS);
    std::vector<editor_core::SelectionRange> selections;
    selections.reserve(toSize(selectionCount));
    // With very many selections, or a column selection, the status bar does
    // not count lines, and three more calls per selection can be saved.
    const bool linesMatter = editor_core::selection_lines_matter(toSize(selectionCount), status.rectangular_selection);
    for (sptr_t index = 0; index < selectionCount; ++index) {
        const sptr_t start = editor.send(SCI_GETSELECTIONNSTART, index);
        const sptr_t end = editor.send(SCI_GETSELECTIONNEND, index);

        editor_core::SelectionRange range{};
        // Counting characters walks the text, so skip it for a bare caret.
        range.char_count = start == end ? 0 : toSize(editor.send(SCI_COUNTCHARACTERS, start, end));
        if (linesMatter) {
            const sptr_t lastLine = editor.send(SCI_LINEFROMPOSITION, end);
            range.first_line = toSize(editor.send(SCI_LINEFROMPOSITION, start));
            range.last_line = toSize(lastLine);
            range.ends_at_line_start = editor.send(SCI_POSITIONFROMLINE, lastLine) == end;
        }
        selections.push_back(range);
    }

    return editor_core::status_bar_texts(
        status, rust::Slice<const editor_core::SelectionRange>(selections.data(), selections.size()));
}
