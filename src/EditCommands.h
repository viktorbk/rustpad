#pragma once

#include "editor_core/src/lib.rs.h"

#include <Scintilla.h>

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>
#include <utility>

class Commands;
class DocumentManager;
class ScintillaEditBase;

// The Edit menu's Insert, Copy to Clipboard, Indent, Convert Case to and Line
// Operations commands. Each follows what Notepad++ does for it: which text it
// takes (the selection, the selected lines or the whole document) and where
// the selection is afterwards. The text work itself is done by the Rust core.
class EditCommands : public QObject
{
    Q_OBJECT

public:
    // `notify` shows a message with a title to the user.
    using Notify = std::function<void(const QString &title, const QString &text)>;

    EditCommands(ScintillaEditBase *editor, DocumentManager *documents, Commands *commands, Notify notify,
                 QObject *parent = nullptr);

    // Greys out the commands that need a selection, and the line ending the
    // document has already. Call when the selection or the document may have
    // changed.
    void refreshStates();

signals:
    // Something the status bar or the menus show has changed without the text
    // changing: the document's line ending.
    void stateChanged();

private:
    void registerCommands();

    void insertDateTime(bool longDate);
    void insertCustomDateTime();
    void copyToClipboard(const QString &text);
    void copyAllNames();

    void indent(bool forwards);
    void setLineIndent(sptr_t line, sptr_t indent);

    void convertCase(editor_core::TextCase textCase);
    sptr_t convertCaseOfRange(sptr_t start, sptr_t end, editor_core::TextCase textCase, quint64 seed);

    void sortLines(editor_core::LineSort sort, bool descending);
    void sortLinesInLocaleOrder(bool descending);
    void removeDuplicateLines();
    void removeConsecutiveDuplicateLines();
    void removeEmptyLines(bool blankToo);
    void splitLines();
    void joinLines();
    void insertBlankLine(bool above);

    // Each returns whether the language has the comment symbols it needs.
    bool commentLines(editor_core::CommentMode mode);
    bool commentStream();
    bool uncommentStream(bool tryLines);

    void convertEol(int eolMode);

    void trim(bool leading, bool trailing);
    void eolToSpace();
    void trimAndJoin();
    void convertTabs(editor_core::TabConversion conversion);
    bool hasColumnSelection() const;

    sptr_t send(unsigned int message, uptr_t wParam = 0, sptr_t lParam = 0) const;
    QByteArray textOf(sptr_t start, sptr_t end) const;
    void replaceRange(sptr_t start, sptr_t end, const QByteArray &text);
    void insertText(const QByteArray &text);
    QByteArray eolString() const;
    // First and last line the main selection touches; a selection that ends
    // at the start of a line does not touch that line.
    std::pair<sptr_t, sptr_t> selectionLinesRange() const;

    ScintillaEditBase *m_editor;
    DocumentManager *m_documents;
    Commands *m_commands;
    Notify m_notify;
};
