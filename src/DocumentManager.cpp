#include "DocumentManager.h"

#include "DocumentTabBar.h"

#include <ScintillaEditBase.h>

#include <QMessageBox>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace {

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

DocumentManager::DocumentManager(ScintillaEditBase *editor, DocumentTabBar *tabBar,
                                 std::function<void()> configureDocument, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
    , m_tabBar(tabBar)
    , m_configureDocument(std::move(configureDocument))
{
    connect(m_tabBar, &QTabBar::currentChanged, this, [this](int tabIndex) { showDocument(tabIndex); });
    connect(m_tabBar, &DocumentTabBar::closeRequested, this, [this](int tabIndex) { requestClose(tabIndex); });
    connect(m_tabBar, &DocumentTabBar::newTabRequested, this, [this] { newDocument(); });

    newDocument();
}

void DocumentManager::newDocument()
{
    std::vector<quint32> usedNumbers;
    for (const Document &document : std::as_const(m_documents))
        usedNumbers.push_back(document.untitledNumber);
    const editor_core::UntitledName name =
            editor_core::untitled_name(rust::Slice<const quint32>(usedNumbers.data(), usedNumbers.size()));

    const int id = m_nextId++;
    Document document;
    // The manager holds one reference to each document; the editor adds its
    // own while it shows the document.
    document.pointer = m_editor->send(SCI_CREATEDOCUMENT);
    document.untitledNumber = name.number;
    m_documents.insert(id, document);

    const int tabIndex = m_tabBar->addDocumentTab(toQString(name.title));
    m_tabBar->setTabData(tabIndex, id);
    m_tabBar->setCurrentIndex(tabIndex);
    showDocument(tabIndex); // the first tab becomes current without a signal we can rely on

    m_configureDocument();
    m_editor->send(SCI_EMPTYUNDOBUFFER);
    m_editor->send(SCI_SETSAVEPOINT);
    emit changed();
}

void DocumentManager::requestCloseCurrent()
{
    requestClose(m_tabBar->currentIndex());
}

void DocumentManager::requestClose(int tabIndex)
{
    if (tabIndex >= 0 && tabIndex < count())
        requestClose(QList<int>{tabIndex});
}

void DocumentManager::requestClose(editor_core::CloseScope scope)
{
    refreshModifiedState();
    std::vector<bool> modified;
    for (int tab = 0; tab < count(); ++tab)
        modified.push_back(isModified(tab));
    // rust::Slice needs contiguous bools, which std::vector<bool> does not offer.
    std::unique_ptr<bool[]> flags(new bool[modified.size()]);
    std::copy(modified.begin(), modified.end(), flags.get());

    QList<int> tabIndexes;
    for (std::size_t tab : editor_core::tabs_to_close(scope, static_cast<std::size_t>(std::max(currentIndex(), 0)),
                                                      rust::Slice<const bool>(flags.get(), modified.size())))
        tabIndexes.append(static_cast<int>(tab));
    if (!tabIndexes.isEmpty())
        requestClose(tabIndexes);
}

// There is no saving yet, so closing a changed document can only discard it;
// the question is asked once for all affected documents. The dialog is opened
// without blocking: Qt for WebAssembly cannot wait inside a nested event loop.
void DocumentManager::requestClose(QList<int> tabIndexes)
{
    refreshModifiedState();
    QStringList changedTitles;
    for (int tab : std::as_const(tabIndexes)) {
        if (isModified(tab))
            changedTitles.append(title(tab));
    }
    if (changedTitles.isEmpty()) {
        closeNow(tabIndexes);
        return;
    }

    const QString question = changedTitles.size() == 1
            ? tr("\"%1\" has changes that are not saved.\nClose it and discard the changes?").arg(changedTitles.first())
            : tr("%1 documents have changes that are not saved.\nClose them and discard the changes?").arg(changedTitles.size());
    auto *box = new QMessageBox(QMessageBox::Question, tr("Close"), question,
                                QMessageBox::Discard | QMessageBox::Cancel, m_editor->window());
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setDefaultButton(QMessageBox::Cancel);

    // Tab positions can change while the question is open, so remember ids.
    QList<int> ids;
    for (int tab : std::as_const(tabIndexes))
        ids.append(documentId(tab));
    connect(box, &QMessageBox::finished, this, [this, ids](int result) {
        if (result == QMessageBox::Discard) {
            QList<int> stillOpen;
            for (int tab = count() - 1; tab >= 0; --tab) {
                if (ids.contains(documentId(tab)))
                    stillOpen.append(tab);
            }
            closeNow(stillOpen);
        }
        m_editor->setFocus();
    });
    box->open();
}

void DocumentManager::closeNow(QList<int> tabIndexes)
{
    // Highest index first, so earlier removals do not shift later ones.
    std::sort(tabIndexes.begin(), tabIndexes.end(), std::greater<int>());

    // Like Notepad++, closing the last document leaves a fresh empty one. The
    // closing documents give up their numbers first, so it is "new 1" again.
    if (tabIndexes.size() == count()) {
        for (Document &document : m_documents)
            document.untitledNumber = 0;
        newDocument();
    }

    for (int tab : std::as_const(tabIndexes)) {
        const int id = documentId(tab);
        m_tabBar->removeTab(tab); // if it was shown, another tab is shown now
        if (const auto document = m_documents.constFind(id); document != m_documents.constEnd()) {
            m_editor->send(SCI_RELEASEDOCUMENT, 0, document->pointer);
            m_documents.erase(document);
        }
    }
    emit changed();
}

void DocumentManager::activate(int tabIndex)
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

QString DocumentManager::title(int tabIndex) const
{
    return m_tabBar->tabText(tabIndex);
}

bool DocumentManager::isModified(int tabIndex) const
{
    return m_documents.value(documentId(tabIndex)).modified;
}

void DocumentManager::refreshModifiedState()
{
    const auto document = m_documents.find(m_shownId);
    if (document == m_documents.end())
        return;
    const bool modified = m_editor->send(SCI_GETMODIFY) != 0;
    if (modified == document->modified)
        return;
    document->modified = modified;
    for (int tab = 0; tab < count(); ++tab) {
        if (documentId(tab) == m_shownId)
            m_tabBar->setTabModified(tab, modified);
    }
}

int DocumentManager::documentId(int tabIndex) const
{
    return m_tabBar->tabData(tabIndex).toInt();
}

void DocumentManager::showDocument(int tabIndex)
{
    const int id = tabIndex >= 0 ? documentId(tabIndex) : 0;
    const auto target = m_documents.constFind(id);
    if (id == m_shownId || target == m_documents.constEnd())
        return;

    if (const auto shown = m_documents.find(m_shownId); shown != m_documents.end()) {
        shown->anchor = m_editor->send(SCI_GETANCHOR);
        shown->caret = m_editor->send(SCI_GETCURRENTPOS);
        shown->firstVisibleLine = m_editor->send(SCI_GETFIRSTVISIBLELINE);
        shown->xOffset = m_editor->send(SCI_GETXOFFSET);
    }

    m_editor->send(SCI_SETDOCPOINTER, 0, target->pointer);
    m_shownId = id;
    // The horizontal scroll range was tracked for the previous document.
    m_editor->send(SCI_SETSCROLLWIDTH, 1);
    m_editor->send(SCI_SETSEL, static_cast<uptr_t>(target->anchor), target->caret);
    m_editor->send(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(target->firstVisibleLine));
    m_editor->send(SCI_SETXOFFSET, static_cast<uptr_t>(target->xOffset));
    emit changed();
}
