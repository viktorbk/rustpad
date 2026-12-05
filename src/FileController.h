#pragma once

#include "editor_core/src/lib.rs.h"

#include <QList>
#include <QObject>

#include <functional>

class DocumentManager;
class QWidget;

// The File menu's work: opening and saving documents, and asking about
// unsaved changes before documents are closed.
//
// Everything here is asynchronous. The browser's file pickers answer later,
// and Qt for WebAssembly cannot wait inside a dialog, so each step continues
// in a callback.
class FileController : public QObject
{
    Q_OBJECT

public:
    // `window` is the parent for dialogs and gets the keyboard focus back
    // when an operation is over.
    FileController(DocumentManager *documents, QWidget *window, QWidget *editor, QObject *parent = nullptr);

    void open();
    void save();
    void saveAs();
    void saveCopyAs();
    // Saves every changed document that has a file. Documents without one
    // need Save As, which the browser only allows one at a time.
    void saveAll();
    void reload();
    void rename();

    // These ask, one document at a time, whether to save unsaved changes.
    void requestCloseCurrent();
    void requestCloseTab(int tabIndex);
    void requestClose(editor_core::CloseScope scope);

private:
    using Done = std::function<void(bool saved)>;

    void saveDocument(int id, Done done);
    void saveDocumentAs(int id, Done done);
    void saveNext(QList<int> ids, QStringList failures);
    void requestClose(QList<int> ids);
    void closeNext();
    void loadReloaded(int id);
    void addOpenedFile(const QString &name, const QByteArray &bytes, int fileId);
    void openHeldFile(const QString &name, int fileId);
    void showError(const QString &title, const QString &text);
    void finish();

    DocumentManager *m_documents;
    QWidget *m_window;
    QWidget *m_editor;
    // Documents still to be closed by the request in progress.
    QList<int> m_closeQueue;
    bool m_closing = false;
};
