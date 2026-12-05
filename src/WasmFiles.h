#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>

// Files on the user's computer, reached through the browser.
//
// Where the browser has the File System Access API (Chrome, Edge), a file that
// was opened or saved through a picker can later be read and written in place;
// such a file is identified by a file id. Elsewhere files come in through an
// upload field and go out as downloads, and the file id is 0.
//
// Every call returns at once; the callback runs when the browser is done.
namespace wasm_files {

struct OpenedFile {
    int fileId = 0;
    // The chosen file is one the app already holds; its content was not read.
    bool alreadyOpen = false;
    // The file could not be read; only its name is known.
    bool unreadable = false;
    QString name;
    QByteArray bytes;
};

enum class SaveStatus {
    Failed,
    Saved,
    Cancelled,
    // Nothing was written: the chosen file is open in another document.
    OpenElsewhere,
};

struct SaveResult {
    SaveStatus status = SaveStatus::Failed;
    // The file the content went to, if it can be written in place later; with
    // OpenElsewhere, the file that was chosen.
    int fileId = 0;
    QString name;
    QString error;
};

// Lets the user choose one or more files to open. An empty list means none
// were chosen.
void open(std::function<void(const QList<OpenedFile> &)> done);

// Reads a file again. `error` is empty on success.
void read(int fileId, std::function<void(const QByteArray &bytes, const QString &error)> done);

// Overwrites the file with `bytes`.
void save(int fileId, const QByteArray &bytes, std::function<void(const SaveResult &)> done);

// Lets the user choose where to save `bytes`. With `keepFile` the chosen file
// gets a file id for later saves. `ownFileId` is the file the document has
// already, or 0; a file that another document has open is not written to.
void saveAs(const QString &suggestedName, const QByteArray &bytes, bool keepFile, int ownFileId,
            std::function<void(const SaveResult &)> done);

// Forgets a file id that is no longer needed.
void release(int fileId);

// Makes the browser ask before the page is closed or reloaded.
void setUnsavedWarning(bool enabled);

} // namespace wasm_files
