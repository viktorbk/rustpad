#include "DocumentManager.h"

#include "DocumentTabBar.h"

#include <ScintillaEditBase.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <vector>

namespace {

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

DocumentManager::DocumentManager(ScintillaEditBase *editor, DocumentTabBar *tabBar,
                                 std::function<void()> configureDocument,
                                 std::function<void(int language)> attachLanguage, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
    , m_tabBar(tabBar)
    , m_configureDocument(std::move(configureDocument))
    , m_attachLanguage(std::move(attachLanguage))
{
    connect(m_tabBar, &QTabBar::currentChanged, this, [this](int tabIndex) { showDocument(tabIndex); });
    // Every change to the text of the document the editor points at counts.
    connect(m_editor, &ScintillaEditBase::modified, this, [this](Scintilla::ModificationFlags type) {
        constexpr int textChange = static_cast<int>(Scintilla::ModificationFlags::InsertText)
                | static_cast<int>(Scintilla::ModificationFlags::DeleteText);
        if ((static_cast<int>(type) & textChange) == 0)
            return;
        if (const auto document = m_documents.find(m_lentId != 0 ? m_lentId : m_shownId); document != m_documents.end())
            ++document->changes;
    });

    newDocument();
}

int DocumentManager::newDocument()
{
    std::vector<quint32> usedNumbers;
    for (const Document &document : std::as_const(m_documents))
        usedNumbers.push_back(document.untitledNumber);
    const editor_core::UntitledName name =
            editor_core::untitled_name(rust::Slice<const quint32>(usedNumbers.data(), usedNumbers.size()));

    const int id = createDocument(toQString(name.title), name.number);
    emit changed();
    return id;
}

void DocumentManager::fillNewDocument(int id, const QByteArray &text)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    withDocument(id, [&] { loadText(text, std::nullopt); });
    document->prefilled = true;
    emit changed();
}

int DocumentManager::addFileDocument(const QString &name, const QByteArray &text, editor_core::FileEncoding encoding,
                                     std::optional<int> eolMode, int fileId)
{
    const int id = createDocument(name, 0);
    Document &document = m_documents[id];
    document.untitled = false;
    document.fileId = fileId;
    document.encoding = encoding;
    loadText(text, eolMode);
    useLanguageOfFile(id, name);
    emit changed();
    return id;
}

void DocumentManager::reloadDocument(int id, const QByteArray &text, editor_core::FileEncoding encoding,
                                     std::optional<int> eolMode)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    document->encoding = encoding;
    withDocument(id, [&] { loadText(text, eolMode); });
    // Where the view was belongs to the old content: the new one starts at
    // its top, and its width is measured afresh (tracking only ever widens).
    if (id == m_shownId) {
        m_editor->send(SCI_SETXOFFSET, 0);
        m_editor->send(SCI_SETSCROLLWIDTH, 1);
    } else {
        document->anchor = 0;
        document->caret = 0;
        document->firstVisibleLine = 0;
        document->xOffset = 0;
        document->scrollWidth = 1;
    }
    setModified(id, false);
    emit changed();
}

// Creates an empty document, gives it a tab and shows it.
int DocumentManager::createDocument(const QString &title, quint32 untitledNumber)
{
    const int id = m_nextId++;
    Document document;
    // The manager holds one reference to each document; the editor adds its
    // own while it shows the document.
    document.pointer = m_editor->send(SCI_CREATEDOCUMENT);
    document.untitledNumber = untitledNumber;
    m_documents.insert(id, document);

    const int tabIndex = m_tabBar->addDocumentTab(title);
    m_tabBar->setTabData(tabIndex, id);
    m_tabBar->setCurrentIndex(tabIndex);
    showDocument(tabIndex); // the first tab becomes current before it has its id

    m_configureDocument();
    m_editor->send(SCI_EMPTYUNDOBUFFER);
    m_editor->send(SCI_SETSAVEPOINT);
    return id;
}

// Fills the document the editor points at. Loading is not an edit: it cannot
// be undone and leaves the document unmodified.
void DocumentManager::loadText(const QByteArray &text, std::optional<int> eolMode)
{
    if (eolMode)
        m_editor->send(SCI_SETEOLMODE, static_cast<uptr_t>(*eolMode));
    m_editor->send(SCI_SETUNDOCOLLECTION, 0);
    m_editor->send(SCI_CLEARALL);
    // SCI_ADDTEXT takes a length, so text with NUL bytes arrives whole.
    m_editor->send(SCI_ADDTEXT, static_cast<uptr_t>(text.size()), reinterpret_cast<sptr_t>(text.constData()));
    m_editor->send(SCI_SETUNDOCOLLECTION, 1);
    m_editor->send(SCI_EMPTYUNDOBUFFER);
    m_editor->send(SCI_SETSAVEPOINT);
    m_editor->send(SCI_GOTOPOS, 0);
}

void DocumentManager::close(QList<int> ids)
{
    ids.removeIf([this](int id) { return !contains(id); });
    if (ids.isEmpty())
        return;

    // Like Notepad++, closing the last document leaves a fresh empty one. The
    // closing documents give up their numbers first, so it is "new 1" again.
    if (ids.size() == count()) {
        for (Document &document : m_documents)
            document.untitledNumber = 0;
        createDocument(toQString(editor_core::untitled_name(rust::Slice<const quint32>()).title), 1);
    }

    for (int id : std::as_const(ids)) {
        m_tabBar->removeTab(indexOf(id)); // if it was shown, another tab is shown now
        m_editor->send(SCI_RELEASEDOCUMENT, 0, m_documents.value(id).pointer);
        m_documents.remove(id);
    }
    emit changed();
}

void DocumentManager::activate(int id)
{
    activateTab(indexOf(id));
}

void DocumentManager::activateTab(int tabIndex)
{
    if (tabIndex >= 0 && tabIndex < count())
        m_tabBar->setCurrentIndex(tabIndex);
}

void DocumentManager::activateNext()
{
    if (count() > 1)
        m_tabBar->setCurrentIndex((currentIndex() + 1) % count());
}

void DocumentManager::activatePrevious()
{
    if (count() > 1)
        m_tabBar->setCurrentIndex((currentIndex() + count() - 1) % count());
}

int DocumentManager::count() const
{
    return m_tabBar->count();
}

int DocumentManager::currentIndex() const
{
    return m_tabBar->currentIndex();
}

int DocumentManager::currentId() const
{
    return idAt(currentIndex());
}

int DocumentManager::idAt(int tabIndex) const
{
    return tabIndex >= 0 && tabIndex < count() ? m_tabBar->tabData(tabIndex).toInt() : 0;
}

int DocumentManager::indexOf(int id) const
{
    for (int tab = 0; tab < count(); ++tab) {
        if (idAt(tab) == id)
            return tab;
    }
    return -1;
}

QList<int> DocumentManager::ids() const
{
    QList<int> result;
    for (int tab = 0; tab < count(); ++tab)
        result.append(idAt(tab));
    return result;
}

bool DocumentManager::contains(int id) const
{
    return m_documents.contains(id);
}

QString DocumentManager::title(int id) const
{
    return m_tabBar->tabText(indexOf(id));
}

bool DocumentManager::isModified(int id) const
{
    return m_documents.value(id).modified;
}

bool DocumentManager::isUntitled(int id) const
{
    return m_documents.value(id).untitled;
}

int DocumentManager::fileId(int id) const
{
    return m_documents.value(id).fileId;
}

editor_core::FileEncoding DocumentManager::encoding(int id) const
{
    return m_documents.value(id).encoding;
}

int DocumentManager::documentForFile(int fileId) const
{
    if (fileId == 0)
        return 0;
    for (auto document = m_documents.constBegin(); document != m_documents.constEnd(); ++document) {
        if (document->fileId == fileId)
            return document.key();
    }
    return 0;
}

bool DocumentManager::isPristine(int id)
{
    refreshModifiedState();
    const auto document = m_documents.constFind(id);
    if (document == m_documents.constEnd() || !document->untitled || document->untitledNumber == 0 || document->modified)
        return false;
    // Unmodified, a prefilled document holds exactly the text it started with.
    if (document->prefilled)
        return true;
    bool empty = false;
    withDocument(id, [&] { empty = m_editor->send(SCI_GETLENGTH) == 0; });
    return empty;
}

bool DocumentManager::anyModified() const
{
    return std::any_of(m_documents.constBegin(), m_documents.constEnd(),
                       [](const Document &document) { return document.modified; });
}

bool DocumentManager::anyModifiedWithFile() const
{
    return std::any_of(m_documents.constBegin(), m_documents.constEnd(),
                       [](const Document &document) { return document.modified && document.fileId != 0; });
}

QByteArray DocumentManager::text(int id)
{
    QByteArray result;
    withDocument(id, [&] {
        const sptr_t length = m_editor->send(SCI_GETLENGTH);
        const char *characters = reinterpret_cast<const char *>(m_editor->send(SCI_GETCHARACTERPOINTER));
        result = QByteArray(characters, static_cast<qsizetype>(length));
    });
    return result;
}

void DocumentManager::setTitle(int id, const QString &title)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    // A chosen name is no longer one of the numbered "new N" names.
    document->untitledNumber = 0;
    m_tabBar->setTabText(indexOf(id), title);
    emit changed();
}

void DocumentManager::setFile(int id, const QString &name, int fileId)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    document->untitled = false;
    document->untitledNumber = 0;
    document->fileId = fileId;
    m_tabBar->setTabText(indexOf(id), name);
    useLanguageOfFile(id, name);
    emit changed();
}

int DocumentManager::language(int id) const
{
    return m_documents.value(id).language;
}

void DocumentManager::setLanguage(int id, int language, LanguageSource source)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    document->languageSource = source;
    if (document->language == language)
        return;
    document->language = language;
    withDocument(id, [&] { m_attachLanguage(language); });
    emit changed();
}

void DocumentManager::chooseLanguage(int id, int language)
{
    setLanguage(id, language, LanguageSource::Menu);
}

void DocumentManager::setDetectedLanguage(int id, int language)
{
    setLanguage(id, language, LanguageSource::Content);
}

bool DocumentManager::wantsLanguageDetection(int id) const
{
    const auto document = m_documents.constFind(id);
    return document != m_documents.constEnd() && document->untitled && document->languageSource != LanguageSource::Menu
            && document->language == cmd::IDM_LANG_TEXT;
}

// The language of a document that has got a file name. As in Notepad++, a
// choice made in the Language menu stays, and otherwise the name decides: by
// its extension or, for names like "Makefile", as a whole. A name that says
// nothing leaves a language recognised in the text alone (saving a "#!"
// script under a name without extension must not undo that), and has the
// first line looked at where the language came from the old name.
void DocumentManager::useLanguageOfFile(int id, const QString &name)
{
    const LanguageSource source = m_documents.value(id).languageSource;
    if (source == LanguageSource::Menu)
        return;

    const QByteArray utf8 = name.toUtf8();
    const int byName = static_cast<int>(
            editor_core::language_for_file(rust::Str(utf8.constData(), static_cast<std::size_t>(utf8.size()))));
    if (byName != cmd::IDM_LANG_TEXT) {
        setLanguage(id, byName, LanguageSource::FileName);
        return;
    }
    if (source == LanguageSource::Content)
        return;

    const QByteArray start = textStart(id, 256);
    const int byFirstLine = static_cast<int>(editor_core::language_from_first_line(rust::Slice<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(start.constData()), static_cast<std::size_t>(start.size()))));
    setLanguage(id, byFirstLine, byFirstLine != cmd::IDM_LANG_TEXT ? LanguageSource::Content : LanguageSource::None);
}

QByteArray DocumentManager::textStart(int id, qsizetype maxBytes)
{
    QByteArray result;
    withDocument(id, [&] {
        const sptr_t length = qMin<sptr_t>(m_editor->send(SCI_GETLENGTH), maxBytes);
        const char *characters = reinterpret_cast<const char *>(m_editor->send(SCI_GETRANGEPOINTER, 0, length));
        result = QByteArray(characters, static_cast<qsizetype>(length));
    });
    return result;
}

quint64 DocumentManager::revision(int id) const
{
    return m_documents.value(id).changes;
}

void DocumentManager::markSaved(int id, quint64 revision)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end())
        return;
    // Text typed while the file was being written is not in the file. The
    // file then holds a state the document has left, so nothing counts as
    // saved: the save point is put where undoing and redoing cannot reach it.
    const bool unchanged = document->changes == revision;
    withDocument(id, [&] {
        if (unchanged)
            m_editor->send(SCI_SETSAVEPOINT);
        else
            m_editor->send(SCI_SETUNDOSAVEPOINT, static_cast<uptr_t>(-1));
    });
    setModified(id, !unchanged);
    emit changed();
}

void DocumentManager::endUndoAction(int id)
{
    withDocument(id, [&] { m_editor->send(SCI_ENDUNDOACTION); });
}

void DocumentManager::refreshModifiedState()
{
    // While the editor is lent to another document, its state says nothing
    // about the shown one.
    if (m_lentId == 0 && contains(m_shownId))
        setModified(m_shownId, m_editor->send(SCI_GETMODIFY) != 0);
}

void DocumentManager::setModified(int id, bool modified)
{
    const auto document = m_documents.find(id);
    if (document == m_documents.end() || document->modified == modified)
        return;
    document->modified = modified;
    m_tabBar->setTabModified(indexOf(id), modified);
}

void DocumentManager::showDocument(int tabIndex)
{
    const int id = idAt(tabIndex);
    const auto target = m_documents.constFind(id);
    if (id == m_shownId || target == m_documents.constEnd())
        return;

    if (const auto shown = m_documents.find(m_shownId); shown != m_documents.end())
        rememberViewState(*shown);

    m_editor->send(SCI_SETDOCPOINTER, 0, target->pointer);
    m_shownId = id;
    restoreViewState(*target);
    emit changed();
}

void DocumentManager::rememberViewState(Document &document) const
{
    document.anchor = m_editor->send(SCI_GETANCHOR);
    document.caret = m_editor->send(SCI_GETCURRENTPOS);
    document.firstVisibleLine = m_editor->send(SCI_GETFIRSTVISIBLELINE);
    document.xOffset = m_editor->send(SCI_GETXOFFSET);
    document.scrollWidth = m_editor->send(SCI_GETSCROLLWIDTH);
}

void DocumentManager::restoreViewState(const Document &document) const
{
    m_editor->send(SCI_SETSEL, static_cast<uptr_t>(document.anchor), document.caret);
    m_editor->send(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(document.firstVisibleLine));
    // The scroll range belongs to the editor, not the document, and was
    // measured for the previous one. It has to be this document's again before
    // the horizontal position is set, or the scroll bar clamps that to zero.
    m_editor->send(SCI_SETSCROLLWIDTH, static_cast<uptr_t>(document.scrollWidth));
    m_editor->send(SCI_SETXOFFSET, static_cast<uptr_t>(document.xOffset));
}

void DocumentManager::withDocument(int id, const std::function<void()> &action)
{
    const auto target = m_documents.constFind(id);
    if (target == m_documents.constEnd())
        return;
    if (id == m_shownId) {
        action();
        return;
    }
    // Nothing is painted between the two switches, so this is not visible.
    const auto shown = m_documents.find(m_shownId);
    rememberViewState(*shown);
    m_lentId = id;
    m_editor->send(SCI_SETDOCPOINTER, 0, target->pointer);
    action();
    m_editor->send(SCI_SETDOCPOINTER, 0, shown->pointer);
    m_lentId = 0;
    restoreViewState(*shown);
}
