#pragma once

#include "editor_core/src/lib.rs.h"
#include "generated/CommandIds.h"

#include <Scintilla.h>

#include <QHash>
#include <QList>
#include <QObject>

#include <functional>
#include <optional>

class DocumentTabBar;
class ScintillaEditBase;

// The open documents. One editor widget shows them all: each tab owns a
// Scintilla document, and selecting a tab points the editor at that document
// and restores where the caret and the scroll position were.
//
// Documents are identified by an id that stays the same while tabs come and
// go. This class never asks the user anything; FileController does that.
class DocumentManager : public QObject
{
    Q_OBJECT

public:
    // `configureDocument` is called for each new document once the editor
    // shows it, to apply settings Scintilla keeps per document.
    // `attachLanguage` is called with the editor pointing at a document whose
    // language was set, to give that document the language's lexer.
    DocumentManager(ScintillaEditBase *editor, DocumentTabBar *tabBar, std::function<void()> configureDocument,
                    std::function<void(int language)> attachLanguage, QObject *parent = nullptr);

    // A new empty document named "new N". Returns its id.
    int newDocument();

    // Gives a new document a text of the app's own, such as the welcome text.
    // That is not an edit: it cannot be undone, the document stays unmodified,
    // and until the user changes it, it still makes way for an opened file.
    void fillNewDocument(int id, const QByteArray &text);

    // A document holding the content of a file. `text` is UTF-8; `eolMode` is
    // the Scintilla line-ending mode, or empty to keep the default. `fileId`
    // identifies the file for saving in place (0 if that is not possible).
    int addFileDocument(const QString &name, const QByteArray &text, editor_core::FileEncoding encoding,
                        std::optional<int> eolMode, int fileId);

    // Replaces the content of a document with what its file holds now.
    void reloadDocument(int id, const QByteArray &text, editor_core::FileEncoding encoding, std::optional<int> eolMode);

    // Closes without asking. Closing every document leaves a fresh "new 1".
    void close(QList<int> ids);

    void activate(int id);
    void activateTab(int tabIndex);
    void activateNext();
    void activatePrevious();

    int count() const;
    int currentIndex() const;
    int currentId() const;
    int idAt(int tabIndex) const;
    int indexOf(int id) const;
    QList<int> ids() const; // in tab order
    bool contains(int id) const;

    QString title(int id) const;
    bool isModified(int id) const;
    // No file name yet: a "new N" document, renamed or not.
    bool isUntitled(int id) const;
    int fileId(int id) const;
    editor_core::FileEncoding encoding(int id) const;
    // The Language menu command of the document's language; cmd::IDM_LANG_TEXT
    // for normal text.
    int language(int id) const;
    // The language the user picked in the Language menu. It stays whatever the
    // document is named or holds later.
    void chooseLanguage(int id, int language);
    // A language recognised in the document's text. It stays until a file name
    // names another one.
    void setDetectedLanguage(int id, int language);
    // Whether the language may be guessed from the text: a document without a
    // file name that is still normal text, and not because the user said so.
    bool wantsLanguageDetection(int id) const;
    // The document that has this file open, or 0.
    int documentForFile(int fileId) const;
    // An untouched "new N" document, the kind an opened file replaces.
    bool isPristine(int id);
    bool anyModified() const;
    // Whether a changed document has a file it can be saved to in place,
    // which is what Save All saves.
    bool anyModifiedWithFile() const;

    // The document's text as UTF-8.
    QByteArray text(int id);

    // A number that changes whenever the document's text does. Reading and
    // writing files takes time in which the user can go on typing; the number
    // from before, compared with the one after, tells whether the text that
    // was written or is about to be replaced is still the document's text.
    quint64 revision(int id) const;

    void setTitle(int id, const QString &title);
    // The document now belongs to this file (after Save As).
    void setFile(int id, const QString &name, int fileId);
    // The document's file holds the text the document had at `revision`. If
    // the text has changed since, the document stays unsaved.
    void markSaved(int id, quint64 revision);
    // Closes the undo action a macro opened in the document with
    // SCI_BEGINUNDOACTION while it was shown.
    void endUndoAction(int id);

    // Call after the editor's content may have changed: updates the saved or
    // unsaved state of the shown document.
    void refreshModifiedState();

signals:
    // Another document is shown, or the set or state of documents changed.
    void changed();

private:
    // Where a document's language comes from, which decides what may replace it.
    enum class LanguageSource {
        None,
        FileName,
        Content,
        Menu,
    };

    struct Document {
        sptr_t pointer = 0;
        quint32 untitledNumber = 0;
        bool untitled = true;
        bool modified = false;
        // Started with a text of the app's own; see fillNewDocument().
        bool prefilled = false;
        int fileId = 0;
        editor_core::FileEncoding encoding = editor_core::FileEncoding::Utf8;
        int language = cmd::IDM_LANG_TEXT;
        LanguageSource languageSource = LanguageSource::None;
        // Counts the changes to the text; see revision().
        quint64 changes = 0;
        // View state while another document is shown.
        sptr_t anchor = 0;
        sptr_t caret = 0;
        sptr_t firstVisibleLine = 0;
        sptr_t xOffset = 0;
        // Width of the horizontal scroll range Scintilla has measured so far.
        sptr_t scrollWidth = 1;
    };

    int createDocument(const QString &title, quint32 untitledNumber);
    void loadText(const QByteArray &text, std::optional<int> eolMode);
    void showDocument(int tabIndex);
    void rememberViewState(Document &document) const;
    void restoreViewState(const Document &document) const;
    // Runs `action` with the editor pointing at the document, then puts the
    // shown document back.
    void withDocument(int id, const std::function<void()> &action);
    void setModified(int id, bool modified);
    void setLanguage(int id, int language, LanguageSource source);
    // Works out the language of a document that has got a file name.
    void useLanguageOfFile(int id, const QString &name);
    // The first bytes of the document's text.
    QByteArray textStart(int id, qsizetype maxBytes);

    ScintillaEditBase *m_editor;
    DocumentTabBar *m_tabBar;
    std::function<void()> m_configureDocument;
    std::function<void(int)> m_attachLanguage;
    QHash<int, Document> m_documents;
    int m_nextId = 1;
    int m_shownId = 0;
    // The document the editor temporarily points at instead of the shown one,
    // or 0.
    int m_lentId = 0;
};
