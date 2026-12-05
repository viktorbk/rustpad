#include "FileController.h"

#include "DocumentManager.h"
#include "WasmFiles.h"

#include <QEvent>
#include <QGuiApplication>
#include <QInputDialog>
#include <QInputMethod>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QVarLengthArray>
#include <QWidget>

#include <optional>

namespace {

rust::Slice<const std::uint8_t> bytesOf(const QByteArray &bytes)
{
    return {reinterpret_cast<const std::uint8_t *>(bytes.constData()), static_cast<std::size_t>(bytes.size())};
}

QByteArray toByteArray(const rust::Vec<std::uint8_t> &bytes)
{
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

// The Scintilla line-ending mode for a file, or nothing if the file has no
// line ending to tell by.
std::optional<int> eolModeOf(const editor_core::DecodedFile &file)
{
    if (!file.has_line_ending)
        return std::nullopt;
    switch (file.eol) {
    case editor_core::EolMode::Windows:
        return SC_EOL_CRLF;
    case editor_core::EolMode::Macintosh:
        return SC_EOL_CR;
    default:
        return SC_EOL_LF;
    }
}

// Puts the keyboard focus where it belongs once a dialog is up. Qt for
// WebAssembly does not get this right by itself:
//   - in a question, the focus lands on the second button, so Enter would
//     pick "No" although "Yes" is the default;
//   - with a text field, typed text only arrives once the window's hidden
//     input element has the browser's keyboard focus, which asking for the
//     input panel arranges.
class DialogFocus : public QObject
{
public:
    explicit DialogFocus(QDialog *dialog)
        : QObject(dialog)
    {
        dialog->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::WindowActivate) {
            QTimer::singleShot(0, watched, [dialog = static_cast<QDialog *>(watched)] {
                if (auto *field = dialog->findChild<QLineEdit *>()) {
                    field->setFocus();
                    field->selectAll();
                    QGuiApplication::inputMethod()->show();
                } else if (auto *box = qobject_cast<QMessageBox *>(dialog); box && box->defaultButton()) {
                    box->defaultButton()->setFocus();
                }
            });
        }
        return false;
    }
};

// A dialog that reports its answer through a callback instead of blocking.
void ask(QWidget *parent, QMessageBox::Icon icon, const QString &title, const QString &text,
         QMessageBox::StandardButtons buttons, QMessageBox::StandardButton defaultButton,
         std::function<void(int button)> answered)
{
    auto *box = new QMessageBox(icon, title, text, buttons, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setDefaultButton(defaultButton);
    // Escape never saves and never discards: it takes the mildest answer.
    if (buttons.testFlag(QMessageBox::Cancel))
        box->setEscapeButton(QMessageBox::Cancel);
    else if (buttons.testFlag(QMessageBox::No))
        box->setEscapeButton(QMessageBox::No);
    new DialogFocus(box);
    QObject::connect(box, &QMessageBox::finished, parent, [answered = std::move(answered)](int button) { answered(button); });
    box->open();
}

// Like Notepad++, a file that is open in one tab is not written to from another.
QString openElsewhereMessage(const QString &name)
{
    return QCoreApplication::translate("FileController",
                                       "\"%1\" is open in another tab and was not written to.\n"
                                       "Close that tab first, or choose another name.")
            .arg(name);
}

} // namespace

FileController::FileController(DocumentManager *documents, QWidget *window, QWidget *editor, QObject *parent)
    : QObject(parent)
    , m_documents(documents)
    , m_window(window)
    , m_editor(editor)
{
}

void FileController::open()
{
    wasm_files::open([this](const QList<wasm_files::OpenedFile> &files) {
        // An untouched "new 1" makes way for the opened files, as in Notepad++.
        const int current = m_documents->currentId();
        const bool replaceCurrent = m_documents->count() == 1 && m_documents->isPristine(current);

        int opened = 0;
        QStringList unreadable;
        for (const wasm_files::OpenedFile &file : files) {
            if (file.unreadable) {
                unreadable.append(file.name);
                continue;
            }
            if (file.alreadyOpen) {
                if (const int existing = m_documents->documentForFile(file.fileId)) {
                    m_documents->activate(existing);
                } else {
                    // The app holds the file but no tab shows it. Its content
                    // was not read with the others, so it is read now: an
                    // empty tab here would overwrite the file when saved.
                    openHeldFile(file.name, file.fileId);
                }
                continue;
            }
            addOpenedFile(file.name, file.bytes, file.fileId);
            ++opened;
        }
        if (replaceCurrent && opened > 0)
            m_documents->close({current});
        if (unreadable.isEmpty())
            finish();
        else
            showError(tr("Open"), tr("Could not read:\n%1").arg(unreadable.join(QLatin1Char('\n'))));
    });
}

void FileController::addOpenedFile(const QString &name, const QByteArray &bytes, int fileId)
{
    const editor_core::DecodedFile decoded = editor_core::decode_file(bytesOf(bytes));
    m_documents->addFileDocument(name, toByteArray(decoded.text), decoded.encoding, eolModeOf(decoded), fileId);
}

void FileController::openHeldFile(const QString &name, int fileId)
{
    wasm_files::read(fileId, [this, name, fileId](const QByteArray &bytes, const QString &error) {
        if (!error.isEmpty()) {
            wasm_files::release(fileId);
            showError(tr("Open"), tr("Could not read:\n%1").arg(name));
        } else if (const int existing = m_documents->documentForFile(fileId)) {
            m_documents->activate(existing);
        } else {
            addOpenedFile(name, bytes, fileId);
            finish();
        }
    });
}

void FileController::save()
{
    saveDocument(m_documents->currentId(), [this](bool) { finish(); });
}

void FileController::saveAs()
{
    saveDocumentAs(m_documents->currentId(), [this](bool) { finish(); });
}

void FileController::saveCopyAs()
{
    const int id = m_documents->currentId();
    const QByteArray bytes = toByteArray(editor_core::encode_file(bytesOf(m_documents->text(id)), m_documents->encoding(id)));
    wasm_files::saveAs(m_documents->title(id), bytes, false, m_documents->fileId(id), [this](const wasm_files::SaveResult &result) {
        if (result.status == wasm_files::SaveStatus::Failed)
            showError(tr("Save a Copy As"), result.error);
        else if (result.status == wasm_files::SaveStatus::OpenElsewhere)
            showError(tr("Save a Copy As"), openElsewhereMessage(result.name));
        finish();
    });
}

void FileController::saveAll()
{
    m_documents->refreshModifiedState();
    QList<int> ids;
    for (int id : m_documents->ids()) {
        if (m_documents->isModified(id) && m_documents->fileId(id) != 0)
            ids.append(id);
    }
    saveNext(ids, {});
}

// Saves the listed documents one after another and reports the ones that failed.
void FileController::saveNext(QList<int> ids, QStringList failures)
{
    if (ids.isEmpty()) {
        if (!failures.isEmpty())
            showError(tr("Save All"), tr("Could not save:\n%1").arg(failures.join(QLatin1Char('\n'))));
        finish();
        return;
    }
    const int id = ids.takeFirst();
    if (!m_documents->contains(id)) {
        saveNext(ids, failures);
        return;
    }
    const QString name = m_documents->title(id);
    const quint64 revision = m_documents->revision(id);
    const QByteArray bytes = toByteArray(editor_core::encode_file(bytesOf(m_documents->text(id)), m_documents->encoding(id)));
    wasm_files::save(m_documents->fileId(id), bytes, [this, id, revision, name, ids, failures](const wasm_files::SaveResult &result) mutable {
        if (result.status == wasm_files::SaveStatus::Saved)
            m_documents->markSaved(id, revision);
        else
            failures.append(QStringLiteral("%1: %2").arg(name, result.error));
        saveNext(ids, failures);
    });
}

void FileController::reload()
{
    const int id = m_documents->currentId();
    if (m_documents->fileId(id) == 0)
        return;
    m_documents->refreshModifiedState();
    if (!m_documents->isModified(id)) {
        loadReloaded(id);
        return;
    }
    ask(m_window, QMessageBox::Question, tr("Reload"),
        tr("Are you sure you want to reload \"%1\" and lose the changes made here?").arg(m_documents->title(id)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No, [this, id](int button) {
            if (button == QMessageBox::Yes)
                loadReloaded(id);
            else
                finish();
        });
}

void FileController::loadReloaded(int id)
{
    const quint64 revision = m_documents->revision(id);
    wasm_files::read(m_documents->fileId(id), [this, id, revision](const QByteArray &bytes, const QString &error) {
        if (!error.isEmpty()) {
            showError(tr("Reload"), error);
            return;
        }
        if (!m_documents->contains(id)) {
            finish();
            return;
        }
        const auto replace = [this, id, bytes] {
            if (m_documents->contains(id)) {
                const editor_core::DecodedFile decoded = editor_core::decode_file(bytesOf(bytes));
                m_documents->reloadDocument(id, toByteArray(decoded.text), decoded.encoding, eolModeOf(decoded));
            }
            finish();
        };
        if (m_documents->revision(id) == revision) {
            replace();
            return;
        }
        // The user went on typing while the file was being read: that is asked
        // about like any other changes a reload would throw away.
        m_documents->activate(id);
        ask(m_window, QMessageBox::Question, tr("Reload"),
            tr("Are you sure you want to reload \"%1\" and lose the changes made here?").arg(m_documents->title(id)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No, [this, replace](int button) {
                if (button == QMessageBox::Yes)
                    replace();
                else
                    finish();
            });
    });
}

// Gives a document without a file another name on its tab.
void FileController::rename()
{
    const int id = m_documents->currentId();
    if (!m_documents->isUntitled(id))
        return;

    auto *dialog = new QInputDialog(m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Rename Current Tab"));
    dialog->setLabelText(tr("New name:"));
    dialog->setTextValue(m_documents->title(id));
    new DialogFocus(dialog);
    connect(dialog, &QInputDialog::finished, this, [this, dialog, id](int result) {
        const QString name = dialog->textValue().trimmed();
        if (result != QDialog::Accepted || name.isEmpty() || !m_documents->contains(id)) {
            finish();
            return;
        }
        for (int other : m_documents->ids()) {
            if (other != id && m_documents->title(other) == name) {
                showError(tr("Rename Current Tab"), tr("The name \"%1\" is already used by another tab.").arg(name));
                return;
            }
        }
        m_documents->setTitle(id, name);
        finish();
    });
    dialog->open();
}

void FileController::requestCloseCurrent()
{
    requestClose(QList<int>{m_documents->currentId()});
}

void FileController::requestCloseTab(int tabIndex)
{
    if (const int id = m_documents->idAt(tabIndex))
        requestClose(QList<int>{id});
}

void FileController::requestClose(editor_core::CloseScope scope)
{
    m_documents->refreshModifiedState();
    const QList<int> ids = m_documents->ids();
    QVarLengthArray<bool, 64> modified; // one flag per tab
    for (int id : ids)
        modified.append(m_documents->isModified(id));

    QList<int> toClose;
    for (std::size_t tab : editor_core::tabs_to_close(
                 scope, static_cast<std::size_t>(qMax(m_documents->currentIndex(), 0)),
                 rust::Slice<const bool>(modified.constData(), static_cast<std::size_t>(modified.size()))))
        toClose.prepend(ids.at(static_cast<qsizetype>(tab))); // left to right
    requestClose(toClose);
}

void FileController::requestClose(QList<int> ids)
{
    if (m_closing || ids.isEmpty())
        return;
    m_closing = true;
    m_closeQueue = ids;
    closeNext();
}

// Closes the documents in the queue from the front. A changed document is
// shown and the user decides: save it, discard it, or stop closing.
void FileController::closeNext()
{
    m_documents->refreshModifiedState();
    while (!m_closeQueue.isEmpty() && !m_documents->isModified(m_closeQueue.first())) {
        const int id = m_closeQueue.takeFirst();
        if (const int file = m_documents->fileId(id))
            wasm_files::release(file);
        m_documents->close({id});
    }
    if (m_closeQueue.isEmpty()) {
        m_closing = false;
        finish();
        return;
    }

    const int id = m_closeQueue.first();
    m_documents->activate(id);
    ask(m_window, QMessageBox::Question, tr("Save"), tr("Save file \"%1\" ?").arg(m_documents->title(id)),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes, [this, id](int button) {
            const auto discard = [this, id] {
                if (const int file = m_documents->fileId(id))
                    wasm_files::release(file);
                m_documents->close({id});
                m_closeQueue.removeAll(id);
                closeNext();
            };
            const auto stop = [this] {
                m_closeQueue.clear();
                m_closing = false;
                finish();
            };
            if (button == QMessageBox::No) {
                discard();
            } else if (button == QMessageBox::Yes) {
                // Not saved (cancelled or failed): the document stays open.
                saveDocument(id, [discard, stop](bool saved) { saved ? discard() : stop(); });
            } else {
                stop();
            }
        });
}

// Saves to the document's file, or asks where to save if it has none.
void FileController::saveDocument(int id, Done done)
{
    const int file = m_documents->fileId(id);
    if (file == 0) {
        saveDocumentAs(id, std::move(done));
        return;
    }
    const quint64 revision = m_documents->revision(id);
    const QByteArray bytes = toByteArray(editor_core::encode_file(bytesOf(m_documents->text(id)), m_documents->encoding(id)));
    wasm_files::save(file, bytes, [this, id, revision, done = std::move(done)](const wasm_files::SaveResult &result) {
        const bool saved = result.status == wasm_files::SaveStatus::Saved;
        if (saved)
            m_documents->markSaved(id, revision);
        else
            showError(tr("Save"), result.error);
        // Not done if the user typed on while the file was written: closing
        // the document now would lose that.
        done(saved && !m_documents->isModified(id));
    });
}

void FileController::saveDocumentAs(int id, Done done)
{
    // A document that never had a file gets ".txt", as Notepad++ suggests.
    QString suggestedName = m_documents->title(id);
    if (m_documents->isUntitled(id) && !suggestedName.contains(QLatin1Char('.')))
        suggestedName += QStringLiteral(".txt");

    const quint64 revision = m_documents->revision(id);
    const QByteArray bytes = toByteArray(editor_core::encode_file(bytesOf(m_documents->text(id)), m_documents->encoding(id)));
    wasm_files::saveAs(suggestedName, bytes, true, m_documents->fileId(id),
                       [this, id, revision, done = std::move(done)](const wasm_files::SaveResult &result) {
        const bool saved = result.status == wasm_files::SaveStatus::Saved;
        if (saved && m_documents->contains(id)) {
            if (const int previous = m_documents->fileId(id); previous != 0 && previous != result.fileId)
                wasm_files::release(previous);
            m_documents->setFile(id, result.name, result.fileId);
            m_documents->markSaved(id, revision);
        } else if (result.status == wasm_files::SaveStatus::Failed) {
            showError(tr("Save As"), result.error);
        } else if (result.status == wasm_files::SaveStatus::OpenElsewhere) {
            showError(tr("Save As"), openElsewhereMessage(result.name));
        }
        done(saved && !m_documents->isModified(id));
    });
}

void FileController::showError(const QString &title, const QString &text)
{
    ask(m_window, QMessageBox::Warning, title, text, QMessageBox::Ok, QMessageBox::Ok, [this](int) { finish(); });
}

// Every operation ends here: typing continues in the editor.
void FileController::finish()
{
    m_editor->setFocus();
}
