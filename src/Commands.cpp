#include "Commands.h"

#include "editor_core/src/lib.rs.h"

#include <QAction>
#include <QActionGroup>
#include <QBitmap>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QPixmap>
#include <QToolBar>

namespace {

// Notepad++'s toolbar bitmaps use this colour for the transparent background.
const QColor kIconMaskColor(0xC0, 0xC0, 0xC0);

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QIcon toolbarIcon(const QString &name)
{
    QPixmap pixmap(QStringLiteral(":/icons/toolbar/%1.bmp").arg(name));
    pixmap.setMask(pixmap.createMaskFromColor(kIconMaskColor));
    return QIcon(pixmap);
}

} // namespace

Commands::Commands(QObject *parent)
    : QObject(parent)
{
}

void Commands::buildMenuBar(QMenuBar *menuBar)
{
    // Entries come depth-first; menus[d] is the open menu at depth d.
    QList<QMenu *> menus;
    for (const editor_core::MenuEntry &entry : editor_core::menu_entries()) {
        const QString label = toQString(entry.label);
        QMenu *parent = entry.depth > 0 ? menus.value(entry.depth - 1) : nullptr;

        switch (entry.kind) {
        case editor_core::MenuEntryKind::Submenu: {
            QMenu *menu = parent ? parent->addMenu(label) : menuBar->addMenu(label);
            if (!parent)
                m_topLevelMenus.insert(QString(label).remove(QLatin1Char('&')), menu);
            menus.resize(entry.depth);
            menus.append(menu);
            break;
        }
        case editor_core::MenuEntryKind::Separator:
            if (parent)
                parent->addSeparator();
            break;
        default: {
            if (!parent)
                break;
            const int id = static_cast<int>(entry.id);
            QAction *action = m_actions.value(id);
            if (!action) {
                // The shortcut is shown through the text; Qt only binds the
                // key once the command has a handler (see setHandler).
                const QString shortcut = toQString(entry.shortcut);
                action = new QAction(shortcut.isEmpty() ? label : label + QLatin1Char('\t') + shortcut, this);
                action->setEnabled(false);
                action->setIconVisibleInMenu(false);
                m_actions.insert(id, action);
                if (entry.key_sequence.size() > 0)
                    m_keySequences.insert(id, toQString(entry.key_sequence));
            }
            parent->addAction(action);
            break;
        }
        }
    }
}

void Commands::buildToolBar(QToolBar *toolBar)
{
    for (const editor_core::ToolbarEntry &entry : editor_core::toolbar_entries()) {
        if (entry.id == 0) {
            toolBar->addSeparator();
            continue;
        }
        if (QAction *action = m_actions.value(static_cast<int>(entry.id))) {
            action->setIcon(toolbarIcon(toQString(entry.icon)));
            action->setToolTip(toQString(entry.tooltip));
            toolBar->addAction(action);
        }
    }
}

void Commands::setHandler(int id, std::function<void()> handler)
{
    QAction *action = m_actions.value(id);
    if (!action)
        return;
    m_handlers.insert(id, std::move(handler));
    connect(action, &QAction::triggered, this, [this, id] { run(id); });
    if (m_keySequences.contains(id)) {
        const QKeySequence shortcut(m_keySequences.value(id));
        action->setShortcut(shortcut);
        action->setShortcutContext(Qt::WindowShortcut);
        m_ownedShortcuts.insert(shortcut);
    }
    m_handled.insert(id);
    action->setEnabled(true);
}

void Commands::run(int id)
{
    const auto handler = m_handlers.constFind(id);
    if (handler == m_handlers.constEnd())
        return;
    emit aboutToRun(id);
    (*handler)();
    emit finished(id);
}

void Commands::setCheckable(int id)
{
    if (QAction *action = m_actions.value(id))
        action->setCheckable(true);
}

void Commands::setExclusive(const QList<int> &ids)
{
    auto *group = new QActionGroup(this);
    for (int id : ids) {
        if (QAction *action = m_actions.value(id))
            group->addAction(action);
    }
}

void Commands::setEnabled(int id, bool enabled)
{
    if (m_handled.contains(id))
        m_actions.value(id)->setEnabled(enabled);
}

void Commands::setChecked(int id, bool checked)
{
    if (QAction *action = m_actions.value(id))
        action->setChecked(checked);
}

// Asked for every key press in the app, so it is a single lookup.
bool Commands::ownsShortcut(const QKeySequence &keys) const
{
    return m_ownedShortcuts.contains(keys);
}

QString Commands::commandWithShortcut(const QString &shortcut) const
{
    if (shortcut.isEmpty())
        return QString();
    for (const QAction *action : m_actions) {
        const QString text = action->text();
        if (text.section(QLatin1Char('\t'), 1).compare(shortcut, Qt::CaseInsensitive) == 0)
            return text.section(QLatin1Char('\t'), 0, 0).remove(QLatin1Char('&'));
    }
    return QString();
}

QAction *Commands::action(int id) const
{
    return m_actions.value(id);
}

QMenu *Commands::topLevelMenu(const QString &title) const
{
    return m_topLevelMenus.value(title);
}
