#pragma once

#include "editor_core/src/lib.rs.h"

#include <Scintilla.h>

#include <QHash>
#include <QList>
#include <QObject>

#include <functional>

class DocumentTabBar;
class ScintillaEditBase;

// The open documents. One editor widget shows them all: each tab owns a
// Scintilla document, and selecting a tab points the editor at that document
// and restores where the caret and the scroll position were.
class DocumentManager : public QObject
{
    Q_OBJECT

public:
    // `configureDocument` is called for each new document once the editor
    // shows it, to apply settings Scintilla keeps per document.
    DocumentManager(ScintillaEditBase *editor, DocumentTabBar *tabBar,
                    std::function<void()> configureDocument, QObject *parent = nullptr);

    void newDocument();

    // These ask before discarding documents with unsaved changes.
    void requestCloseCurrent();
    void requestClose(int tabIndex);
    void requestClose(editor_core::CloseScope scope);

    void activate(int tabIndex);
    void activateNext();
    void activatePrevious();

    int count() const;
    int currentIndex() const;
    QString title(int tabIndex) const;
    bool isModified(int tabIndex) const;

    // Call after the editor's content may have changed: updates the saved or
    // unsaved state of the current document.
    void refreshModifiedState();

signals:
    // Another document is shown, or the set of documents changed.
    void changed();

private:
    struct Document {
        sptr_t pointer = 0;
        quint32 untitledNumber = 0;
        bool modified = false;
        // View state while another document is shown.
        sptr_t anchor = 0;
        sptr_t caret = 0;
        sptr_t firstVisibleLine = 0;
        sptr_t xOffset = 0;
    };

    int documentId(int tabIndex) const;
    void showDocument(int tabIndex);
    void requestClose(QList<int> tabIndexes);
    void closeNow(QList<int> tabIndexes);

    ScintillaEditBase *m_editor;
    DocumentTabBar *m_tabBar;
    std::function<void()> m_configureDocument;
    QHash<int, Document> m_documents;
    int m_nextId = 1;
    int m_shownId = 0;
};
