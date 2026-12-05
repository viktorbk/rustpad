#include "MainWindow.h"

#include "EditorStatus.h"
#include "EditorStatusBar.h"
#include "EditorWidget.h"

#ifdef EDITOR_TEST_HOOKS
#include "TestHooks.h"
#endif

#include <Scintilla.h>

namespace {

const char *const kEditorFont = "DejaVu Sans Mono"; // bundled with Qt for WebAssembly
constexpr int kEditorFontSize = 11;
constexpr int kTabWidth = 4;
constexpr int kLineNumberMargin = 0;

// Scintilla colours are 0xBBGGRR. These match Notepad++'s default theme.
constexpr int kLineNumberForeground = 0x808080;
constexpr int kLineNumberBackground = 0xE4E4E4;

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_editor(new EditorWidget(this))
    , m_statusBar(new EditorStatusBar(this))
{
    setWindowTitle(QStringLiteral("Editor"));
    setCentralWidget(m_editor);
    setStatusBar(m_statusBar);
    configureEditor();

    // Scintilla reports every change of content, caret or selection here.
    connect(m_editor, &ScintillaEditBase::updateUi, this, [this] { refreshStatusBar(); });
    refreshStatusBar();

#ifdef EDITOR_TEST_HOOKS
    test_hooks::install(m_editor, m_statusBar);
#endif

    m_editor->setFocus();
}

void MainWindow::configureEditor()
{
    m_editor->send(SCI_SETCODEPAGE, SC_CP_UTF8);
    m_editor->sends(SCI_STYLESETFONT, STYLE_DEFAULT, kEditorFont);
    m_editor->send(SCI_STYLESETSIZE, STYLE_DEFAULT, kEditorFontSize);
    m_editor->send(SCI_STYLECLEARALL);

    m_editor->send(SCI_SETTABWIDTH, kTabWidth);

    // Size the horizontal scroll bar to the longest line seen instead of
    // Scintilla's fixed 2000 pixels, so it only appears when a line needs it.
    m_editor->send(SCI_SETSCROLLWIDTH, 1);
    m_editor->send(SCI_SETSCROLLWIDTHTRACKING, 1);

    m_editor->send(SCI_STYLESETFORE, STYLE_LINENUMBER, kLineNumberForeground);
    m_editor->send(SCI_STYLESETBACK, STYLE_LINENUMBER, kLineNumberBackground);
    const sptr_t marginWidth = m_editor->sends(SCI_TEXTWIDTH, STYLE_LINENUMBER, "_9999");
    m_editor->send(SCI_SETMARGINWIDTHN, kLineNumberMargin, marginWidth);

#ifdef Q_OS_WASM
    // Scintilla's built-in context menu and its drag-and-drop of selected text
    // both wait in a nested event loop (QMenu::exec, QDrag::exec). Qt for
    // WebAssembly cannot run one without Asyncify, so both are switched off.
    m_editor->send(SCI_USEPOPUP, SC_POPUP_NEVER);
    m_editor->send(SCI_SETDRAGDROPENABLED, 0);
#endif
}

void MainWindow::refreshStatusBar()
{
    m_statusBar->showTexts(statusBarTexts(*m_editor));
}
