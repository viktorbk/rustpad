#pragma once

class Commands;
class DocumentManager;
class DocumentTabBar;
class EditorStatusBar;
class QMenuBar;
class QToolBar;
class QToolButton;
class ScintillaEditBase;

namespace test_hooks {

// The parts of the main window the end-to-end tests look at.
struct Subjects {
    ScintillaEditBase *editor = nullptr;
    EditorStatusBar *statusBar = nullptr;
    Commands *commands = nullptr;
    QMenuBar *menuBar = nullptr;
    QToolBar *toolBar = nullptr;
    DocumentTabBar *tabBar = nullptr;
    DocumentManager *documents = nullptr;
    QToolButton *newButton = nullptr;
    QToolButton *listButton = nullptr;
    QToolButton *closeButton = nullptr;
};

// Publishes `globalThis.editorTest` in the page so the end-to-end tests can
// read the app's state and find where to click:
//   text(), send(message, wParam, lParam), statusBar()   editor and status bar
//   statusBarPanels()         [{text, width, neededWidth}] for the six panels
//   tabs()                    {current, tabs: [{title, modified, file}]}; `file` says
//                             whether the document can be saved back to its file
//   command(id)               {enabled, checked, text} or null
//   trigger(id)               runs a command as its menu item would
//   rect(what)                [x, y, width, height] in page coordinates, or null, for
//                             "menu:<title>", "item:<id>" (in the open menu),
//                             "itemtext:<text>" (a row of the open menu by its text),
//                             "submenu:<text>" (a row that opens a submenu), "tool:<id>",
//                             "tab:<index>", "tabclose:<index>", "button:new|list|close",
//                             "popup" (the open menu or dialog), "dialogbutton:<text>",
//                             "editor" (the text area)
//   popupItems()              texts of the entries in the open menu
//   dialogText()              what the open dialog says: the text of a message box,
//                             the labels of any other dialog; null without a dialog
void install(const Subjects &subjects);

} // namespace test_hooks
