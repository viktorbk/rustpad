#include "MainWindow.h"

#include "EditorWidget.h"
#include "editor_core/src/lib.rs.h"

#ifdef EDITOR_TEST_HOOKS
#include "TestHooks.h"
#endif

#include <ILexer.h> // must precede Lexilla.h, which uses Scintilla::ILexer5
#include <Lexilla.h>
#include <Scintilla.h>

#include <QLabel>
#include <QStatusBar>

// Defined by the statically linked Lexilla; its header only declares CreateLexer.
extern "C" int LEXILLA_CALL GetLexerCount();

namespace {

const char *const kEditorFont = "DejaVu Sans Mono"; // bundled with Qt for WebAssembly
constexpr int kEditorFontSize = 11;
constexpr int kTabWidth = 4;
constexpr int kLineNumberMargin = 0;

// Scintilla colours are 0xBBGGRR. These match Notepad++'s default theme.
constexpr int kLineNumberForeground = 0x808080;
constexpr int kLineNumberBackground = 0xE4E4E4;

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_editor(new EditorWidget(this))
{
    setWindowTitle(QStringLiteral("Editor"));
    setCentralWidget(m_editor);
    configureEditor();

    // Placeholder until the real status bar: the text comes from the Rust
    // core, which gets the lexer count from Lexilla through C++.
    const rust::String banner = editor_core::core_banner(GetLexerCount());
    statusBar()->addPermanentWidget(new QLabel(toQString(banner), this));

#ifdef EDITOR_TEST_HOOKS
    test_hooks::install(m_editor);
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
