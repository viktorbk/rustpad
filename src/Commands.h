#pragma once

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

class QAction;
class QMenu;
class QMenuBar;
class QToolBar;

// All menu and toolbar commands, keyed by Notepad++'s command ids (see
// generated/CommandIds.h). The menu tree and the toolbar layout come from the
// Rust core. A command stays disabled until a handler is registered for it.
class Commands : public QObject
{
    Q_OBJECT

public:
    explicit Commands(QObject *parent = nullptr);

    void buildMenuBar(QMenuBar *menuBar);
    void buildToolBar(QToolBar *toolBar);

    // Registers what the command does and enables it.
    void setHandler(int id, std::function<void()> handler);
    void setCheckable(int id);
    // Makes the commands a set of which exactly one is ticked: choosing the
    // ticked one again leaves it ticked.
    void setExclusive(const QList<int> &ids);

    // Ignored for commands without a handler.
    void setEnabled(int id, bool enabled);
    void setChecked(int id, bool checked);

    // Whether the key combination is the shortcut of a command that has a
    // handler, even if that command is greyed out at the moment.
    bool ownsShortcut(const QKeySequence &keys) const;

    QAction *action(int id) const;
    // Top-level menu by its title without the access-key marker, e.g. "Window".
    QMenu *topLevelMenu(const QString &title) const;

private:
    QHash<int, QAction *> m_actions;
    QHash<int, QString> m_keySequences;
    QHash<QString, QMenu *> m_topLevelMenus;
    QSet<int> m_handled;
    // The shortcuts of the commands that have a handler.
    QSet<QKeySequence> m_ownedShortcuts;
};
