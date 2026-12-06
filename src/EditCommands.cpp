#include "EditCommands.h"

#include "Commands.h"
#include "DocumentManager.h"
#include "generated/CommandIds.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <ScintillaEditBase.h>

#include <QClipboard>
#include <QCollator>
#include <QDateTime>
#include <QGuiApplication>
#include <QList>
#include <QLocale>
#include <QRandomGenerator>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <tuple>
#include <vector>

namespace {

// Notepad++'s default for Settings > Preferences > Multi-Instance & Date >
// "Customize insert Date Time"; the setting itself does not exist here yet.
const char *const kCustomDateTimePicture = "yyyy-MM-dd HH:mm:ss";

constexpr std::array kCaseCommands = {
    cmd::IDM_EDIT_UPPERCASE,          cmd::IDM_EDIT_LOWERCASE,          cmd::IDM_EDIT_PROPERCASE_FORCE,
    cmd::IDM_EDIT_PROPERCASE_BLEND,   cmd::IDM_EDIT_SENTENCECASE_FORCE, cmd::IDM_EDIT_SENTENCECASE_BLEND,
    cmd::IDM_EDIT_INVERTCASE,         cmd::IDM_EDIT_RANDOMCASE,
};

// The EOL Conversion commands and the line ending each one stands for.
constexpr std::array<std::pair<int, int>, 3> kEolCommands = {{
    {cmd::IDM_FORMAT_TODOS, SC_EOL_CRLF},
    {cmd::IDM_FORMAT_TOUNIX, SC_EOL_LF},
    {cmd::IDM_FORMAT_TOMAC, SC_EOL_CR},
}};

rust::Slice<const std::uint8_t> bytesOf(const QByteArray &bytes)
{
    return {reinterpret_cast<const std::uint8_t *>(bytes.constData()), static_cast<std::size_t>(bytes.size())};
}

QByteArray toByteArray(const rust::Vec<std::uint8_t> &bytes)
{
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

rust::Str toStr(const QByteArray &text)
{
    return rust::Str(text.constData(), static_cast<std::size_t>(text.size()));
}

quint64 randomSeed()
{
    return QRandomGenerator::global()->generate64();
}

} // namespace

EditCommands::EditCommands(ScintillaEditBase *editor, DocumentManager *documents, Commands *commands, Notify notify,
                           QObject *parent)
    : QObject(parent)
    , m_editor(editor)
    , m_documents(documents)
    , m_commands(commands)
    , m_notify(std::move(notify))
{
    registerCommands();
}

void EditCommands::registerCommands()
{
    using editor_core::LineSort;
    using editor_core::TextCase;

    // Insert
    m_commands->setHandler(cmd::IDM_EDIT_INSERT_DATETIME_SHORT, [this] { insertDateTime(false); });
    m_commands->setHandler(cmd::IDM_EDIT_INSERT_DATETIME_LONG, [this] { insertDateTime(true); });
    m_commands->setHandler(cmd::IDM_EDIT_INSERT_DATETIME_CUSTOMIZED, [this] { insertCustomDateTime(); });

    // Copy to Clipboard. A browser tells a page the name of a file and never
    // the folder it is in, so the name is all there is to a "full path", and
    // Copy Current Dir. Path stays greyed out.
    const auto copyCurrentName = [this] { copyToClipboard(m_documents->title(m_documents->currentId())); };
    m_commands->setHandler(cmd::IDM_EDIT_FULLPATHTOCLIP, copyCurrentName);
    m_commands->setHandler(cmd::IDM_EDIT_FILENAMETOCLIP, copyCurrentName);
    m_commands->setHandler(cmd::IDM_EDIT_COPY_ALL_NAMES, [this] { copyAllNames(); });
    m_commands->setHandler(cmd::IDM_EDIT_COPY_ALL_PATHS, [this] { copyAllNames(); });

    // Indent
    m_commands->setHandler(cmd::IDM_EDIT_INS_TAB, [this] { indent(true); });
    m_commands->setHandler(cmd::IDM_EDIT_RMV_TAB, [this] { indent(false); });

    // Convert Case to
    const auto caseCommand = [this](int id, TextCase textCase) {
        m_commands->setHandler(id, [this, textCase] { convertCase(textCase); });
    };
    caseCommand(cmd::IDM_EDIT_UPPERCASE, TextCase::Upper);
    caseCommand(cmd::IDM_EDIT_LOWERCASE, TextCase::Lower);
    caseCommand(cmd::IDM_EDIT_PROPERCASE_FORCE, TextCase::ProperForce);
    caseCommand(cmd::IDM_EDIT_PROPERCASE_BLEND, TextCase::ProperBlend);
    caseCommand(cmd::IDM_EDIT_SENTENCECASE_FORCE, TextCase::SentenceForce);
    caseCommand(cmd::IDM_EDIT_SENTENCECASE_BLEND, TextCase::SentenceBlend);
    caseCommand(cmd::IDM_EDIT_INVERTCASE, TextCase::Invert);
    caseCommand(cmd::IDM_EDIT_RANDOMCASE, TextCase::Random);

    // Line Operations
    m_commands->setHandler(cmd::IDM_EDIT_DUP_LINE, [this] { send(SCI_LINEDUPLICATE); });
    m_commands->setHandler(cmd::IDM_EDIT_REMOVE_ANY_DUP_LINES, [this] { removeDuplicateLines(); });
    m_commands->setHandler(cmd::IDM_EDIT_REMOVE_CONSECUTIVE_DUP_LINES, [this] { removeConsecutiveDuplicateLines(); });
    m_commands->setHandler(cmd::IDM_EDIT_SPLIT_LINES, [this] { splitLines(); });
    m_commands->setHandler(cmd::IDM_EDIT_JOIN_LINES, [this] { joinLines(); });
    m_commands->setHandler(cmd::IDM_EDIT_LINE_UP, [this] { send(SCI_MOVESELECTEDLINESUP); });
    m_commands->setHandler(cmd::IDM_EDIT_LINE_DOWN, [this] {
        send(SCI_MOVESELECTEDLINESDOWN);
        // Keep the lines that moved in view.
        send(SCI_SCROLLRANGE, static_cast<uptr_t>(send(SCI_GETSELECTIONEND)), send(SCI_GETSELECTIONSTART));
    });
    m_commands->setHandler(cmd::IDM_EDIT_REMOVEEMPTYLINES, [this] { removeEmptyLines(false); });
    m_commands->setHandler(cmd::IDM_EDIT_REMOVEEMPTYLINESWITHBLANK, [this] { removeEmptyLines(true); });
    m_commands->setHandler(cmd::IDM_EDIT_BLANKLINEABOVECURRENT, [this] { insertBlankLine(true); });
    m_commands->setHandler(cmd::IDM_EDIT_BLANKLINEBELOWCURRENT, [this] { insertBlankLine(false); });

    const auto sortCommand = [this](int id, LineSort sort, bool descending) {
        m_commands->setHandler(id, [this, sort, descending] { sortLines(sort, descending); });
    };
    sortCommand(cmd::IDM_EDIT_SORTLINES_REVERSE_ORDER, LineSort::Reverse, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_RANDOMLY, LineSort::Random, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LEXICOGRAPHIC_ASCENDING, LineSort::Lexicographic, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LEXICOGRAPHIC_DESCENDING, LineSort::Lexicographic, true);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LEXICO_CASE_INSENS_ASCENDING, LineSort::LexicographicIgnoringCase, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LEXICO_CASE_INSENS_DESCENDING, LineSort::LexicographicIgnoringCase, true);
    sortCommand(cmd::IDM_EDIT_SORTLINES_INTEGER_ASCENDING, LineSort::Integer, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_INTEGER_DESCENDING, LineSort::Integer, true);
    sortCommand(cmd::IDM_EDIT_SORTLINES_DECIMALCOMMA_ASCENDING, LineSort::DecimalComma, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_DECIMALCOMMA_DESCENDING, LineSort::DecimalComma, true);
    sortCommand(cmd::IDM_EDIT_SORTLINES_DECIMALDOT_ASCENDING, LineSort::DecimalDot, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_DECIMALDOT_DESCENDING, LineSort::DecimalDot, true);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LENGTH_ASCENDING, LineSort::Length, false);
    sortCommand(cmd::IDM_EDIT_SORTLINES_LENGTH_DESCENDING, LineSort::Length, true);
    m_commands->setHandler(cmd::IDM_EDIT_SORTLINES_LOCALE_ASCENDING, [this] { sortLinesInLocaleOrder(false); });
    m_commands->setHandler(cmd::IDM_EDIT_SORTLINES_LOCALE_DESCENDING, [this] { sortLinesInLocaleOrder(true); });

    // Comment/Uncomment. Notepad++'s names: "block" comments are the ones made
    // line by line, "stream" comments the ones with a start and an end.
    using editor_core::CommentMode;
    m_commands->setHandler(cmd::IDM_EDIT_BLOCK_COMMENT, [this] { commentLines(CommentMode::Toggle); });
    m_commands->setHandler(cmd::IDM_EDIT_BLOCK_COMMENT_SET, [this] { commentLines(CommentMode::Comment); });
    m_commands->setHandler(cmd::IDM_EDIT_BLOCK_UNCOMMENT, [this] { commentLines(CommentMode::Uncomment); });
    m_commands->setHandler(cmd::IDM_EDIT_STREAM_COMMENT, [this] { commentStream(); });
    m_commands->setHandler(cmd::IDM_EDIT_STREAM_UNCOMMENT, [this] { uncommentStream(true); });

    // EOL Conversion
    for (const auto &[command, eolMode] : kEolCommands)
        m_commands->setHandler(command, [this, eolMode] { convertEol(eolMode); });

    // Blank Operations
    using editor_core::TabConversion;
    m_commands->setHandler(cmd::IDM_EDIT_TRIMTRAILING, [this] { trim(false, true); });
    m_commands->setHandler(cmd::IDM_EDIT_TRIMLINEHEAD, [this] { trim(true, false); });
    m_commands->setHandler(cmd::IDM_EDIT_TRIM_BOTH, [this] { trim(true, true); });
    m_commands->setHandler(cmd::IDM_EDIT_EOL2WS, [this] { eolToSpace(); });
    m_commands->setHandler(cmd::IDM_EDIT_TRIMALL, [this] { trimAndJoin(); });
    m_commands->setHandler(cmd::IDM_EDIT_TAB2SW, [this] { convertTabs(TabConversion::TabsToSpaces); });
    m_commands->setHandler(cmd::IDM_EDIT_SW2TAB_LEADING, [this] { convertTabs(TabConversion::SpacesToTabsLeading); });
    m_commands->setHandler(cmd::IDM_EDIT_SW2TAB_ALL, [this] { convertTabs(TabConversion::SpacesToTabsAll); });
}

// Like Notepad++, the case commands are only offered with text selected, and
// EOL Conversion offers the two line endings the document does not have.
void EditCommands::refreshStates()
{
    const bool hasSelection = send(SCI_GETSELECTIONEMPTY) == 0;
    for (const int command : kCaseCommands)
        m_commands->setEnabled(command, hasSelection);
    const sptr_t eolMode = send(SCI_GETEOLMODE);
    for (const auto &[command, mode] : kEolCommands)
        m_commands->setEnabled(command, mode != eolMode);
}

// --- helpers --------------------------------------------------------------------------

sptr_t EditCommands::send(unsigned int message, uptr_t wParam, sptr_t lParam) const
{
    return m_editor->send(message, wParam, lParam);
}

QByteArray EditCommands::textOf(sptr_t start, sptr_t end) const
{
    if (end <= start)
        return QByteArray();
    const char *characters = reinterpret_cast<const char *>(send(SCI_GETRANGEPOINTER, static_cast<uptr_t>(start), end - start));
    return QByteArray(characters, static_cast<qsizetype>(end - start));
}

void EditCommands::replaceRange(sptr_t start, sptr_t end, const QByteArray &text)
{
    send(SCI_SETTARGETRANGE, static_cast<uptr_t>(start), end);
    send(SCI_REPLACETARGET, static_cast<uptr_t>(text.size()), reinterpret_cast<sptr_t>(text.constData()));
}

// Replaces the selection, as typing would.
void EditCommands::insertText(const QByteArray &text)
{
    m_editor->sends(SCI_REPLACESEL, 0, text.constData());
}

QByteArray EditCommands::eolString() const
{
    switch (send(SCI_GETEOLMODE)) {
    case SC_EOL_CRLF:
        return QByteArrayLiteral("\r\n");
    case SC_EOL_CR:
        return QByteArrayLiteral("\r");
    default:
        return QByteArrayLiteral("\n");
    }
}

std::pair<sptr_t, sptr_t> EditCommands::selectionLinesRange() const
{
    const sptr_t start = send(SCI_GETSELECTIONSTART);
    const sptr_t end = send(SCI_GETSELECTIONEND);
    const sptr_t first = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
    sptr_t last = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(end));
    if (first != last && send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(last)) == end)
        --last;
    return {first, last};
}

// --- Insert ---------------------------------------------------------------------------

// The time and the date as the user's system writes them, time first, which
// is Notepad++'s default order (and Windows Notepad's).
void EditCommands::insertDateTime(bool longDate)
{
#ifdef Q_OS_WASM
    const QString text = wasm_browser::localDateTime(longDate);
#else
    const QDateTime now = QDateTime::currentDateTime();
    const QLocale locale = QLocale::system();
    const QString text = locale.toString(now.time(), QLocale::ShortFormat) + QLatin1Char(' ')
            + locale.toString(now.date(), longDate ? QLocale::LongFormat : QLocale::ShortFormat);
#endif
    insertText(text.toUtf8());
}

void EditCommands::insertCustomDateTime()
{
#ifdef Q_OS_WASM
    const std::array<int, 6> now = wasm_browser::localNow();
#else
    const QDateTime current = QDateTime::currentDateTime();
    const std::array<int, 6> now = {current.date().year(), current.date().month(),  current.date().day(),
                                    current.time().hour(), current.time().minute(), current.time().second()};
#endif
    const rust::String text = editor_core::format_date_time(
            kCustomDateTimePicture, now[0], static_cast<std::uint32_t>(now[1]), static_cast<std::uint32_t>(now[2]),
            static_cast<std::uint32_t>(now[3]), static_cast<std::uint32_t>(now[4]), static_cast<std::uint32_t>(now[5]));
    insertText(QByteArray(text.data(), static_cast<qsizetype>(text.size())));
}

// --- Copy to Clipboard ------------------------------------------------------------------

void EditCommands::copyToClipboard(const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
}

// One name to a line, each with a Windows line ending, as Notepad++ copies them.
void EditCommands::copyAllNames()
{
    QString names;
    for (const int id : m_documents->ids())
        names += m_documents->title(id) + QStringLiteral("\r\n");
    copyToClipboard(names);
}

// --- Indent -----------------------------------------------------------------------------

void EditCommands::indent(bool forwards)
{
    const sptr_t line = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETSELECTIONSTART)));
    const sptr_t endLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETSELECTIONEND)));
    if (send(SCI_GETSELECTIONS) > 1 || line != endLine) {
        // Several selections or lines: Scintilla's own Tab and Shift+Tab.
        send(forwards ? SCI_TAB : SCI_BACKTAB);
        return;
    }
    // A caret, or a selection within one line: Tab would replace the selection
    // or indent at the caret, where this command changes the line's indent.
    const sptr_t step = send(SCI_GETTABWIDTH);
    const sptr_t current = send(SCI_GETLINEINDENTATION, static_cast<uptr_t>(line));
    setLineIndent(line, qMax<sptr_t>(0, current + (forwards ? step : -step)));
}

// Changes a line's indent and moves the selection along with the text.
void EditCommands::setLineIndent(sptr_t line, sptr_t indent)
{
    sptr_t start = send(SCI_GETSELECTIONSTART);
    sptr_t end = send(SCI_GETSELECTIONEND);
    const sptr_t before = send(SCI_GETLINEINDENTPOSITION, static_cast<uptr_t>(line));
    send(SCI_SETLINEINDENTATION, static_cast<uptr_t>(line), indent);
    const sptr_t after = send(SCI_GETLINEINDENTPOSITION, static_cast<uptr_t>(line));
    const sptr_t difference = after - before;

    const auto moved = [&](sptr_t position) {
        if (after > before)
            return position >= before ? position + difference : position;
        if (after < before && position >= after)
            return position >= before ? position + difference : after;
        return position;
    };
    start = moved(start);
    end = moved(end);
    send(SCI_SETSEL, static_cast<uptr_t>(start), end);
}

// --- Convert Case to ----------------------------------------------------------------------

void EditCommands::convertCase(editor_core::TextCase textCase)
{
    const quint64 seed = randomSeed();
    const sptr_t count = send(SCI_GETSELECTIONS);
    if (count > 1) {
        // Several selections, or a column selection: each range in turn, in the
        // order they stand in the text, since a conversion can change a range's
        // length in bytes and with it where the later ones are.
        struct Range {
            sptr_t index;
            sptr_t start;
            sptr_t end;
        };
        std::vector<Range> ranges;
        for (sptr_t index = 0; index < count; ++index) {
            ranges.push_back({index, send(SCI_GETSELECTIONNSTART, static_cast<uptr_t>(index)),
                              send(SCI_GETSELECTIONNEND, static_cast<uptr_t>(index))});
        }
        std::sort(ranges.begin(), ranges.end(), [](const Range &a, const Range &b) { return a.start < b.start; });

        send(SCI_BEGINUNDOACTION);
        sptr_t shift = 0;
        for (Range &range : ranges) {
            range.start += shift;
            range.end += shift;
            const sptr_t change = convertCaseOfRange(range.start, range.end, textCase, seed + static_cast<quint64>(range.index));
            range.end += change;
            shift += change;
        }
        for (const Range &range : ranges) {
            send(SCI_SETSELECTIONNSTART, static_cast<uptr_t>(range.index), range.start);
            send(SCI_SETSELECTIONNEND, static_cast<uptr_t>(range.index), range.end);
        }
        send(SCI_ENDUNDOACTION);
        return;
    }

    const sptr_t start = send(SCI_GETSELECTIONSTART);
    sptr_t end = send(SCI_GETSELECTIONEND);
    if (start < end) {
        end += convertCaseOfRange(start, end, textCase, seed);
        send(SCI_SETSEL, static_cast<uptr_t>(start), end);
    }
}

// Returns by how many bytes the range grew.
sptr_t EditCommands::convertCaseOfRange(sptr_t start, sptr_t end, editor_core::TextCase textCase, quint64 seed)
{
    const QByteArray text = textOf(start, end);
    const QByteArray converted = toByteArray(editor_core::convert_case(bytesOf(text), textCase, seed));
    if (converted == text)
        return 0;
    replaceRange(start, end, converted);
    return static_cast<sptr_t>(converted.size() - text.size());
}

// --- Line Operations ----------------------------------------------------------------------

// Sorts the selected lines, or all lines without a selection. With a column
// selection the lines it spans are sorted by the selected columns.
void EditCommands::sortLines(editor_core::LineSort sort, bool descending)
{
    sptr_t fromLine = 0;
    sptr_t toLine = 0;
    sptr_t fromColumn = 0;
    sptr_t toColumn = 0;
    bool hasLineSelection = false;

    if (send(SCI_GETSELECTIONS) > 1) {
        if (send(SCI_SELECTIONISRECTANGLE) == 0 && send(SCI_GETSELECTIONMODE) != SC_SEL_THIN)
            return;
        const sptr_t anchor = send(SCI_GETRECTANGULARSELECTIONANCHOR);
        const sptr_t caret = send(SCI_GETRECTANGULARSELECTIONCARET);
        const sptr_t anchorLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(anchor));
        const sptr_t caretLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(caret));
        fromLine = qMin(anchorLine, caretLine);
        toLine = qMax(anchorLine, caretLine);
        const sptr_t anchorOffset = anchor - send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(anchorLine))
                + send(SCI_GETRECTANGULARSELECTIONANCHORVIRTUALSPACE);
        const sptr_t caretOffset = caret - send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(caretLine))
                + send(SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE);
        fromColumn = qMin(anchorOffset, caretOffset);
        toColumn = qMax(anchorOffset, caretOffset);
    } else {
        hasLineSelection = send(SCI_GETSELECTIONSTART) != send(SCI_GETSELECTIONEND);
        if (hasLineSelection) {
            // A selection within one line is nothing to sort.
            std::tie(fromLine, toLine) = selectionLinesRange();
            if (fromLine == toLine)
                return;
        } else {
            toLine = send(SCI_GETLINECOUNT) - 1;
        }
    }
    if (fromLine >= toLine)
        return;

    const sptr_t start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(fromLine));
    const sptr_t end = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(toLine)) + send(SCI_LINELENGTH, static_cast<uptr_t>(toLine));
    const bool entireDocument = toLine == send(SCI_GETLINECOUNT) - 1;
    const QByteArray text = textOf(start, end);
    const editor_core::LinesResult sorted = editor_core::sort_lines(
            bytesOf(text), toStr(eolString()), entireDocument, sort, descending, static_cast<std::size_t>(fromColumn),
            static_cast<std::size_t>(toColumn), randomSeed());
    if (sorted.failed_line >= 0) {
        m_notify(tr("Sorting Error"),
                 tr("Unable to perform numeric sorting due to line %1.").arg(1 + fromLine + static_cast<sptr_t>(sorted.failed_line)));
        return;
    }
    if (sorted.changed)
        replaceRange(start, end, toByteArray(sorted.text));
    if (hasLineSelection) {
        send(SCI_SETSELECTIONSTART, static_cast<uptr_t>(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(fromLine))));
        send(SCI_SETSELECTIONEND, static_cast<uptr_t>(send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(toLine))));
    }
}

// Sorts the way the user's language does: ignoring case, with digits read as
// numbers. Unlike the other sorts, the empty line a document ends with is
// not sorted along, as in Notepad++.
void EditCommands::sortLinesInLocaleOrder(bool descending)
{
    if (send(SCI_GETSELECTIONS) != 1)
        return;
    const sptr_t lineCount = send(SCI_GETLINECOUNT);
    const sptr_t length = send(SCI_GETLENGTH);
    const sptr_t anchor = send(SCI_GETANCHOR);
    const sptr_t caret = send(SCI_GETCURRENTPOS);
    const bool hasSelection = anchor != caret;

    sptr_t topLine = 0;
    sptr_t bottomLine = lineCount - 1;
    if (hasSelection) {
        topLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(qMin(anchor, caret)));
        bottomLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(qMax(anchor, caret)));
        if (send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(bottomLine)) == qMax(anchor, caret))
            --bottomLine;
    } else if (send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(bottomLine)) == length) {
        --bottomLine;
    }
    if (bottomLine - topLine + 1 < 2)
        return;

    // The lines without their line endings; the last line of the document has none.
    const bool reachesEnd = bottomLine == lineCount - 1;
    const sptr_t start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(topLine));
    const sptr_t end = reachesEnd ? length : send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(bottomLine + 1));
    QList<QByteArray> lines;
    for (sptr_t line = topLine; line <= bottomLine; ++line) {
        lines.append(textOf(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line)), send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line))));
    }

#ifdef Q_OS_WASM
    const QList<int> order = wasm_browser::localeSortOrder(lines, descending);
#else
    QList<int> order(lines.size());
    std::iota(order.begin(), order.end(), 0);
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const int result = collator.compare(QString::fromUtf8(lines.at(a)), QString::fromUtf8(lines.at(b)));
        return descending ? result > 0 : result < 0;
    });
#endif

    const QByteArray eol = eolString();
    QByteArray sorted;
    for (qsizetype index = 0; index < order.size(); ++index) {
        sorted += lines.at(order.at(index));
        if (index + 1 < order.size() || !reachesEnd)
            sorted += eol;
    }
    if (sorted != textOf(start, end))
        replaceRange(start, end, sorted);
    if (hasSelection)
        send(SCI_SETSEL, static_cast<uptr_t>(start), start + static_cast<sptr_t>(sorted.size()));
}

void EditCommands::removeDuplicateLines()
{
    sptr_t fromLine = 0;
    sptr_t toLine = send(SCI_GETLINECOUNT) - 1;
    if (send(SCI_GETSELECTIONSTART) != send(SCI_GETSELECTIONEND)) {
        std::tie(fromLine, toLine) = selectionLinesRange();
        if (fromLine == toLine)
            return;
    }
    if (fromLine >= toLine)
        return;

    const sptr_t start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(fromLine));
    const sptr_t end = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(toLine)) + send(SCI_LINELENGTH, static_cast<uptr_t>(toLine));
    const bool entireDocument = toLine == send(SCI_GETLINECOUNT) - 1;
    const editor_core::LinesResult result =
            editor_core::remove_duplicate_lines(bytesOf(textOf(start, end)), toStr(eolString()), entireDocument);
    if (result.changed)
        replaceRange(start, end, toByteArray(result.text));
}

void EditCommands::removeConsecutiveDuplicateLines()
{
    const sptr_t lastLine = send(SCI_GETLINECOUNT) - 1;
    sptr_t startLine = 0;
    sptr_t endLine = lastLine;
    if (send(SCI_GETANCHOR) != send(SCI_GETCURRENTPOS)) {
        const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
        startLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETSELECTIONSTART)));
        endLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionEnd));
        if (selectionEnd == send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine)))
            --endLine;
    }
    if (startLine >= endLine)
        return;

    const sptr_t start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(startLine));
    const sptr_t end = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine)) + send(SCI_LINELENGTH, static_cast<uptr_t>(endLine));
    const editor_core::LinesResult result =
            editor_core::remove_consecutive_duplicate_lines(bytesOf(textOf(start, end)), endLine == lastLine);
    if (result.changed)
        replaceRange(start, end, toByteArray(result.text));
}

// Without a selection, in the whole document; with one, the empty lines that
// lie inside it.
void EditCommands::removeEmptyLines(bool blankToo)
{
    const sptr_t length = send(SCI_GETLENGTH);
    const sptr_t selectionStart = send(SCI_GETSELECTIONSTART);
    const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
    const bool wholeDocument = selectionStart == selectionEnd;

    sptr_t start = 0;
    sptr_t end = length;
    if (!wholeDocument) {
        // A line the selection starts in the middle of is not empty inside it.
        const sptr_t line = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionStart));
        start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        if (start != selectionStart)
            start = line + 1 < send(SCI_GETLINECOUNT) ? send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line + 1)) : length;
        end = selectionEnd;
        if (start >= end)
            return;
    }

    const editor_core::LinesResult result = editor_core::remove_empty_lines(bytesOf(textOf(start, end)), blankToo, end == length);
    if (!result.changed)
        return;
    replaceRange(start, end, toByteArray(result.text));
    if (!wholeDocument)
        send(SCI_SETSEL, static_cast<uptr_t>(qMin(selectionStart, start)), start + static_cast<sptr_t>(result.text.size()));
}

// Breaks the selected lines where they are wider than the window.
void EditCommands::splitLines()
{
    if (send(SCI_GETSELECTIONS) != 1)
        return;
    const auto [first, last] = selectionLinesRange();
    const sptr_t anchor = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(first));
    const sptr_t caret = send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last));
    send(SCI_SETSELECTION, static_cast<uptr_t>(caret), anchor);
    send(SCI_TARGETFROMSELECTION);
    send(SCI_LINESSPLIT, 0);
}

void EditCommands::joinLines()
{
    const auto [first, last] = selectionLinesRange();
    if (first == last)
        return;
    const sptr_t anchor = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(first));
    const sptr_t caret = send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(last));
    send(SCI_SETSELECTION, static_cast<uptr_t>(caret), anchor);
    send(SCI_TARGETFROMSELECTION);
    send(SCI_LINESJOIN);
}

// A new empty line above or below the caret's line, with the caret on it.
void EditCommands::insertBlankLine(bool above)
{
    const QByteArray eol = eolString();
    const sptr_t line = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETCURRENTPOS)));
    if (above) {
        const sptr_t position = line == 0 ? 0 : send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line)) - eol.size();
        m_editor->sends(SCI_INSERTTEXT, static_cast<uptr_t>(position), eol.constData());
        send(SCI_SETEMPTYSELECTION, static_cast<uptr_t>(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line))));
    } else {
        if (line == send(SCI_GETLINECOUNT) - 1)
            m_editor->sends(SCI_APPENDTEXT, static_cast<uptr_t>(eol.size()), eol.constData());
        else
            m_editor->sends(SCI_INSERTTEXT, static_cast<uptr_t>(send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line)) + eol.size()), eol.constData());
        send(SCI_SETEMPTYSELECTION, static_cast<uptr_t>(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line + 1))));
    }
}

// --- Comment/Uncomment ----------------------------------------------------------------------

// Comments, uncomments or toggles the lines the selection touches, each line
// for itself. A language without a line comment gets its start and end
// symbols around each line instead.
bool EditCommands::commentLines(editor_core::CommentMode mode)
{
    const editor_core::CommentSymbols symbols =
            editor_core::language_comments(static_cast<std::uint32_t>(m_documents->language(m_documents->currentId())));
    bool wrap = false;
    if (symbols.line.empty()) {
        if (symbols.start.empty() || symbols.end.empty())
            return false;
        // Taking such comments away is done wherever they start and end.
        if (mode == editor_core::CommentMode::Uncomment)
            return uncommentStream(false);
        wrap = true;
    }

    const sptr_t selectionStart = send(SCI_GETSELECTIONSTART);
    const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
    const bool caretAtStart = send(SCI_GETCURRENTPOS) < selectionEnd;
    const sptr_t startLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionStart));
    sptr_t endLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionEnd));
    // A selection that ends at the start of a line does not take that line in.
    if (endLine > startLine && selectionEnd == send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine)))
        --endLine;

    const sptr_t blockStart = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(startLine));
    const sptr_t blockEnd = send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(endLine));
    const editor_core::CommentResult result = editor_core::comment_lines(
            bytesOf(textOf(blockStart, blockEnd)), static_cast<std::size_t>(selectionStart - blockStart),
            static_cast<std::size_t>(selectionEnd - blockStart), mode, symbols, wrap);
    if (result.changed) {
        replaceRange(blockStart, blockEnd, toByteArray(result.text));
        // The selection keeps to the text it held, with the caret at the end it was at.
        const sptr_t start = blockStart + static_cast<sptr_t>(result.selection_start);
        const sptr_t end = blockStart + static_cast<sptr_t>(result.selection_end);
        send(SCI_SETSEL, static_cast<uptr_t>(caretAtStart ? end : start), caretAtStart ? start : end);
    }

    // No line comment was there to remove: perhaps a start-and-end comment is.
    if (mode == editor_core::CommentMode::Uncomment && result.uncommented == 0)
        return uncommentStream(false);
    return true;
}

// Puts the language's start and end symbols around the selection, or around
// the text of the caret's line.
bool EditCommands::commentStream()
{
    const editor_core::CommentSymbols symbols =
            editor_core::language_comments(static_cast<std::uint32_t>(m_documents->language(m_documents->currentId())));
    if (symbols.start.empty() || symbols.end.empty())
        return !symbols.line.empty() && commentLines(editor_core::CommentMode::Comment);

    const QByteArray opening = QByteArray(symbols.start.data(), static_cast<qsizetype>(symbols.start.size())) + ' ';
    const QByteArray closing = ' ' + QByteArray(symbols.end.data(), static_cast<qsizetype>(symbols.end.size()));
    sptr_t start = send(SCI_GETSELECTIONSTART);
    sptr_t end = send(SCI_GETSELECTIONEND);
    const bool caretAtStart = send(SCI_GETCURRENTPOS) < end;
    if (end <= start) {
        const sptr_t line = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(start));
        start = send(SCI_GETLINEINDENTPOSITION, static_cast<uptr_t>(line));
        end = send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
    }

    send(SCI_BEGINUNDOACTION);
    m_editor->sends(SCI_INSERTTEXT, static_cast<uptr_t>(start), opening.constData());
    start += opening.size();
    end += opening.size();
    m_editor->sends(SCI_INSERTTEXT, static_cast<uptr_t>(end), closing.constData());
    send(SCI_SETSEL, static_cast<uptr_t>(caretAtStart ? end : start), caretAtStart ? start : end);
    send(SCI_ENDUNDOACTION);
    return true;
}

// Removes the start-and-end comments the selection lies in or holds, one
// after the other, the way Notepad++'s undoStreamComment finds them: by
// looking for the symbols before and after both ends of the selection.
bool EditCommands::uncommentStream(bool tryLines)
{
    const editor_core::CommentSymbols symbols =
            editor_core::language_comments(static_cast<std::uint32_t>(m_documents->language(m_documents->currentId())));
    if (symbols.start.empty() || symbols.end.empty())
        return !symbols.line.empty() && tryLines && commentLines(editor_core::CommentMode::Uncomment);

    const QByteArray startSymbol(symbols.start.data(), static_cast<qsizetype>(symbols.start.size()));
    const QByteArray endSymbol(symbols.end.data(), static_cast<qsizetype>(symbols.end.size()));
    // A search from a later to an earlier position goes backwards.
    const auto find = [this](const QByteArray &text, sptr_t from, sptr_t to) {
        send(SCI_SETTARGETRANGE, static_cast<uptr_t>(from), to);
        return send(SCI_SEARCHINTARGET, static_cast<uptr_t>(text.size()), reinterpret_cast<sptr_t>(text.constData()));
    };
    // A comment lies around a position if the nearest symbol before it is a
    // start and the nearest after it an end.
    struct Around {
        sptr_t startBefore;
        sptr_t endBefore;
        sptr_t startAfter;
        sptr_t endAfter;
        bool comment() const
        {
            return startBefore != -1 && endAfter != -1 && (endBefore == -1 || startBefore >= endBefore)
                    && (startAfter == -1 || endAfter <= startAfter);
        }
    };
    const auto around = [&](sptr_t position, sptr_t length) {
        return Around{find(startSymbol, position, 0), find(endSymbol, position, 0), find(startSymbol, position, length),
                      find(endSymbol, position, length)};
    };

    bool removedAny = false;
    send(SCI_BEGINUNDOACTION);
    for (;;) {
        const sptr_t selectionStart = send(SCI_GETSELECTIONSTART);
        const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
        const bool caretAtStart = send(SCI_GETCURRENTPOS) < selectionEnd;
        const sptr_t length = send(SCI_GETLENGTH);
        send(SCI_SETSEARCHFLAGS, SCFIND_WORDSTART);

        sptr_t commentStart = -1;
        sptr_t commentEnd = -1;
        const Around atStart = around(selectionStart, length);
        if (atStart.comment()) {
            commentStart = atStart.startBefore;
            commentEnd = atStart.endAfter;
        } else {
            const Around atEnd = around(selectionEnd, length);
            if (atEnd.comment()) {
                commentStart = atEnd.startBefore;
                commentEnd = atEnd.endAfter;
            } else if (atStart.startAfter != -1 && atStart.startAfter < selectionEnd && atEnd.endBefore != -1
                       && atEnd.endBefore > selectionStart) {
                // A whole comment inside the selection: the first one.
                commentStart = atStart.startAfter;
                commentEnd = atStart.endAfter;
            } else {
                break;
            }
        }
        removedAny = true;

        // The end symbol goes first, so that the start symbol's position holds.
        // One space on the inner side of each symbol goes with it.
        sptr_t startLength = startSymbol.size();
        sptr_t endLength = endSymbol.size();
        if (commentEnd > 0 && send(SCI_GETCHARAT, static_cast<uptr_t>(commentEnd - 1)) == ' ') {
            ++endLength;
            --commentEnd;
        }
        send(SCI_DELETERANGE, static_cast<uptr_t>(commentEnd), endLength);
        if (send(SCI_GETCHARAT, static_cast<uptr_t>(commentStart + startLength)) == ' ')
            ++startLength;
        send(SCI_DELETERANGE, static_cast<uptr_t>(commentStart), startLength);

        sptr_t start = selectionStart;
        if (selectionStart > commentStart)
            start -= qMin(startLength, selectionStart - commentStart);
        sptr_t end = selectionEnd - startLength;
        if (selectionEnd >= commentEnd + endLength)
            end -= endLength;
        else if (selectionEnd > commentEnd)
            end -= selectionEnd - commentEnd;
        end = qMax(end, start);
        send(SCI_SETSEL, static_cast<uptr_t>(caretAtStart ? end : start), caretAtStart ? start : end);
    }
    send(SCI_ENDUNDOACTION);
    return removedAny;
}

// --- EOL Conversion -------------------------------------------------------------------------

// Gives every line of the document the line ending, and has new lines get it too.
void EditCommands::convertEol(int eolMode)
{
    send(SCI_SETEOLMODE, static_cast<uptr_t>(eolMode));
    send(SCI_CONVERTEOLS, static_cast<uptr_t>(eolMode));
    emit stateChanged();
}

// --- Blank Operations -------------------------------------------------------------------------

bool EditCommands::hasColumnSelection() const
{
    const sptr_t mode = send(SCI_GETSELECTIONMODE);
    return mode == SC_SEL_RECTANGLE || mode == SC_SEL_THIN;
}

// Trims the lines of the selection, taken as whole lines, or of the document.
void EditCommands::trim(bool leading, bool trailing)
{
    if (hasColumnSelection())
        return;
    const sptr_t caret = send(SCI_GETCURRENTPOS);
    const bool wholeDocument = send(SCI_GETANCHOR) == caret;
    sptr_t start = 0;
    sptr_t end = send(SCI_GETLENGTH);
    if (!wholeDocument) {
        const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
        const sptr_t endLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionEnd));
        start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETSELECTIONSTART)))));
        end = selectionEnd == send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine))
                ? selectionEnd
                : send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(endLine));
    }

    // Where the caret is in its line, to put it back: replacing the text
    // would leave it at the start of what was replaced.
    const sptr_t caretLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(caret));
    const sptr_t caretLineStart = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(caretLine));
    const sptr_t caretIndent = send(SCI_GETLINEINDENTPOSITION, static_cast<uptr_t>(caretLine)) - caretLineStart;
    const sptr_t firstVisibleLine = send(SCI_GETFIRSTVISIBLELINE);

    const editor_core::LinesResult result = editor_core::trim_lines(bytesOf(textOf(start, end)), leading, trailing);
    if (!result.changed)
        return;
    replaceRange(start, end, toByteArray(result.text));
    if (wholeDocument) {
        const sptr_t lineStart = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(caretLine));
        const sptr_t offset = qMax<sptr_t>(0, caret - caretLineStart - (leading ? caretIndent : 0));
        send(SCI_GOTOPOS, static_cast<uptr_t>(qMin(lineStart + offset, send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(caretLine)))));
        send(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(firstVisibleLine));
    } else {
        send(SCI_SETSEL, static_cast<uptr_t>(start), start + static_cast<sptr_t>(result.text.size()));
    }
}

// Joins the lines of the selection or of the document with spaces.
void EditCommands::eolToSpace()
{
    if (hasColumnSelection())
        return;
    send(send(SCI_GETANCHOR) == send(SCI_GETCURRENTPOS) ? SCI_TARGETWHOLEDOCUMENT : SCI_TARGETFROMSELECTION);
    send(SCI_LINESJOIN);
}

void EditCommands::trimAndJoin()
{
    send(SCI_BEGINUNDOACTION);
    const bool wholeDocument = send(SCI_GETANCHOR) == send(SCI_GETCURRENTPOS);
    trim(true, true);
    if (wholeDocument || send(SCI_GETANCHOR) != send(SCI_GETCURRENTPOS))
        eolToSpace();
    send(SCI_ENDUNDOACTION);
}

// Tabs to spaces or spaces to tabs, in the lines of the selection or in the
// whole document.
void EditCommands::convertTabs(editor_core::TabConversion conversion)
{
    if (hasColumnSelection())
        return;
    const sptr_t caret = send(SCI_GETCURRENTPOS);
    const sptr_t caretLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(caret));
    const sptr_t caretOffset = caret - send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(caretLine));
    const bool wholeDocument = send(SCI_GETANCHOR) == caret;

    sptr_t startLine = 0;
    sptr_t endLine = send(SCI_GETLINECOUNT) - 1;
    sptr_t lastLine = endLine;
    if (!wholeDocument) {
        const sptr_t selectionEnd = send(SCI_GETSELECTIONEND);
        startLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETSELECTIONSTART)));
        endLine = lastLine = send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(selectionEnd));
        // A selection that ends at the start of a line does not take that line in.
        if (selectionEnd == send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine)))
            lastLine = endLine - 1;
    }
    if (lastLine < startLine)
        return;

    const sptr_t start = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(startLine));
    const sptr_t end = send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(lastLine));
    const editor_core::TabsResult result = editor_core::convert_tabs(
            bytesOf(textOf(start, end)), static_cast<std::size_t>(send(SCI_GETTABWIDTH)), conversion,
            static_cast<std::size_t>(caretLine - startLine), static_cast<std::size_t>(caretOffset));
    if (!result.changed)
        return;

    const sptr_t firstVisibleLine = send(SCI_GETFIRSTVISIBLELINE);
    replaceRange(start, end, toByteArray(result.text));
    if (wholeDocument) {
        send(SCI_GOTOPOS, static_cast<uptr_t>(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(caretLine)) + static_cast<sptr_t>(result.caret_offset)));
        send(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(firstVisibleLine));
    } else {
        send(SCI_SETSEL, static_cast<uptr_t>(send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(startLine))),
             lastLine != endLine ? send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(endLine))
                                 : send(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(endLine)));
    }
}
