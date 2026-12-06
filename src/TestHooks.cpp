#include "TestHooks.h"

#include "Commands.h"
#include "DocumentManager.h"
#include "DocumentTabBar.h"
#include "EditorStatusBar.h"

#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QToolBar>
#include <QToolButton>

#include <emscripten.h>

namespace {

test_hooks::Subjects g_subjects;
QByteArray g_buffer;

const char *reply(const QByteArray &bytes)
{
    g_buffer = bytes;
    return g_buffer.constData();
}

const char *reply(const QJsonValue &value)
{
    return reply(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
}

QJsonValue toJson(const QRect &rect)
{
    if (!rect.isValid())
        return QJsonValue();
    return QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()};
}

QRect globalRect(const QWidget *widget, const QRect &local)
{
    return local.isValid() ? QRect(widget->mapToGlobal(local.topLeft()), local.size()) : QRect();
}

QRect globalRect(const QWidget *widget)
{
    return widget && widget->isVisible() ? globalRect(widget, widget->rect()) : QRect();
}

QRect rectFor(const QString &what)
{
    const QString kind = what.section(QLatin1Char(':'), 0, 0);
    const QString argument = what.section(QLatin1Char(':'), 1);
    const test_hooks::Subjects &s = g_subjects;

    if (kind == QLatin1String("menu")) {
        for (QAction *action : s.menuBar->actions()) {
            if (QString(action->text()).remove(QLatin1Char('&')) == argument)
                return globalRect(s.menuBar, s.menuBar->actionGeometry(action));
        }
    } else if (kind == QLatin1String("item")) {
        QAction *action = s.commands->action(argument.toInt());
        // The innermost open menu that holds the action.
        const QList<QWidget *> topLevels = QApplication::topLevelWidgets();
        for (QWidget *widget : topLevels) {
            auto *menu = qobject_cast<QMenu *>(widget);
            if (menu && menu->isVisible() && action && menu->actions().contains(action))
                return globalRect(menu, menu->actionGeometry(action));
        }
    } else if (kind == QLatin1String("itemtext")) {
        // A menu row by its text without access-key marker and shortcut, for
        // rows that are no numbered command (the saved macros).
        const QList<QWidget *> topLevels = QApplication::topLevelWidgets();
        for (QWidget *widget : topLevels) {
            auto *menu = qobject_cast<QMenu *>(widget);
            if (!menu || !menu->isVisible())
                continue;
            for (QAction *action : menu->actions()) {
                if (action->text().section(QLatin1Char('\t'), 0, 0).remove(QLatin1Char('&')) == argument)
                    return globalRect(menu, menu->actionGeometry(action));
            }
        }
    } else if (kind == QLatin1String("submenu")) {
        // A row that opens a submenu, by its text, in whichever menu is open.
        const QList<QWidget *> topLevels = QApplication::topLevelWidgets();
        for (QWidget *widget : topLevels) {
            auto *menu = qobject_cast<QMenu *>(widget);
            if (!menu || !menu->isVisible())
                continue;
            for (QAction *action : menu->actions()) {
                if (action->menu() && QString(action->text()).remove(QLatin1Char('&')) == argument)
                    return globalRect(menu, menu->actionGeometry(action));
            }
        }
    } else if (kind == QLatin1String("tool")) {
        if (QAction *action = s.commands->action(argument.toInt()))
            return globalRect(s.toolBar->widgetForAction(action));
    } else if (kind == QLatin1String("tab")) {
        return globalRect(s.tabBar, s.tabBar->tabRect(argument.toInt()));
    } else if (kind == QLatin1String("tabclose")) {
        return globalRect(s.tabBar, s.tabBar->closeButtonRect(argument.toInt()));
    } else if (kind == QLatin1String("button")) {
        if (argument == QLatin1String("new"))
            return globalRect(s.newButton);
        if (argument == QLatin1String("list"))
            return globalRect(s.listButton);
        if (argument == QLatin1String("close"))
            return globalRect(s.closeButton);
    } else if (kind == QLatin1String("popup")) {
        if (QWidget *popup = QApplication::activePopupWidget())
            return globalRect(popup);
        if (QWidget *modal = QApplication::activeModalWidget())
            return globalRect(modal);
    } else if (kind == QLatin1String("dialogbutton")) {
        if (QWidget *modal = QApplication::activeModalWidget()) {
            const QList<QAbstractButton *> buttons = modal->findChildren<QAbstractButton *>();
            for (const QAbstractButton *button : buttons) {
                if (QString(button->text()).remove(QLatin1Char('&')) == argument)
                    return globalRect(button);
            }
        }
    } else if (kind == QLatin1String("editor")) {
        return globalRect(s.editor->viewport());
    }
    return QRect();
}

} // namespace

// Returned pointers stay valid until the next call of any of these functions.
extern "C" {

EMSCRIPTEN_KEEPALIVE int editor_test_send(unsigned int message, unsigned int wParam, int lParam)
{
    return static_cast<int>(g_subjects.editor->send(message, wParam, lParam));
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_text()
{
    const sptr_t length = g_subjects.editor->send(SCI_GETLENGTH);
    g_buffer.resize(length + 1);
    g_subjects.editor->send(SCI_GETTEXT, static_cast<uptr_t>(length), reinterpret_cast<sptr_t>(g_buffer.data()));
    return g_buffer.constData();
}

// The calls below return JSON wrapped in a one-element array.

EMSCRIPTEN_KEEPALIVE const char *editor_test_status_bar()
{
    return reply(QJsonArray::fromStringList(g_subjects.statusBar->texts()));
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_status_bar_panels()
{
    QJsonArray panels;
    for (const EditorStatusBar::PanelInfo &panel : g_subjects.statusBar->panels()) {
        panels.append(QJsonObject{{QStringLiteral("text"), panel.text},
                                  {QStringLiteral("width"), panel.width},
                                  {QStringLiteral("neededWidth"), panel.neededWidth}});
    }
    return reply(panels);
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_tabs()
{
    QJsonArray tabs;
    for (int id : g_subjects.documents->ids()) {
        tabs.append(QJsonObject{{QStringLiteral("title"), g_subjects.documents->title(id)},
                                {QStringLiteral("modified"), g_subjects.documents->isModified(id)},
                                {QStringLiteral("file"), g_subjects.documents->fileId(id) != 0}});
    }
    return reply(QJsonObject{{QStringLiteral("current"), g_subjects.documents->currentIndex()},
                             {QStringLiteral("tabs"), tabs}});
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_command(int id)
{
    const QAction *action = g_subjects.commands->action(id);
    if (!action)
        return reply(QJsonValue());
    return reply(QJsonObject{{QStringLiteral("enabled"), action->isEnabled()},
                             {QStringLiteral("checked"), action->isChecked()},
                             {QStringLiteral("text"), action->text()}});
}

EMSCRIPTEN_KEEPALIVE int editor_test_trigger(int id)
{
    QAction *action = g_subjects.commands->action(id);
    if (!action || !action->isEnabled())
        return 0;
    action->trigger();
    return 1;
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_rect(const char *what)
{
    return reply(toJson(rectFor(QString::fromUtf8(what))));
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_popup_items()
{
    QJsonArray items;
    if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
        for (const QAction *action : menu->actions()) {
            if (!action->isSeparator() && action->isVisible())
                items.append(action->text());
        }
    }
    return reply(items);
}

// The text of the message box that is open, or null.
EMSCRIPTEN_KEEPALIVE const char *editor_test_dialog_text()
{
    QWidget *dialog = QApplication::activeModalWidget();
    if (const auto *box = qobject_cast<QMessageBox *>(dialog))
        return reply(QJsonValue(box->text()));
    if (!dialog)
        return reply(QJsonValue());
    // Any other dialog: what its labels say, one line each.
    QStringList lines;
    for (const QLabel *label : dialog->findChildren<QLabel *>()) {
        if (label->isVisible() && !label->text().isEmpty())
            lines.append(label->text());
    }
    return reply(QJsonValue(lines.join(QLatin1Char('\n'))));
}

} // extern "C"

EM_JS_DEPS(editor_test_hooks, "$UTF8ToString,$stringToUTF8OnStack,$withStackSave");

// EM_JS rather than EM_ASM: the latter splits its JavaScript at top-level commas.
EM_JS(void, editor_test_publish, (), {
    const json = (pointer) => JSON.parse(UTF8ToString(pointer))[0];
    globalThis.editorTest = {
        send: (message, wParam = 0, lParam = 0) => _editor_test_send(message, wParam, lParam),
        text: () => UTF8ToString(_editor_test_text()),
        statusBar: () => json(_editor_test_status_bar()),
        statusBarPanels: () => json(_editor_test_status_bar_panels()),
        tabs: () => json(_editor_test_tabs()),
        command: (id) => json(_editor_test_command(id)),
        trigger: (id) => _editor_test_trigger(id) === 1,
        rect: (what) => withStackSave(() => json(_editor_test_rect(stringToUTF8OnStack(what)))),
        popupItems: () => json(_editor_test_popup_items()),
        dialogText: () => json(_editor_test_dialog_text()),
    };
});

namespace test_hooks {

void install(const Subjects &subjects)
{
    g_subjects = subjects;
    editor_test_publish();
}

} // namespace test_hooks
