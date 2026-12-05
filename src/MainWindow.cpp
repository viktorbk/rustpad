#include "MainWindow.h"

#include "editor_core/src/lib.rs.h"

#include <ILexer.h> // must precede Lexilla.h, which uses Scintilla::ILexer5
#include <Lexilla.h>
#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <QLabel>
#include <QStatusBar>

// Defined by the statically linked Lexilla; its header only declares CreateLexer.
extern "C" int LEXILLA_CALL GetLexerCount();

namespace {

const char *const kEditorFont = "DejaVu Sans Mono"; // bundled with Qt for WebAssembly
constexpr int kEditorFontSize = 11;
constexpr int kLineNumberMargin = 0;

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_editor(new ScintillaEditBase(this))
{
    setWindowTitle(QStringLiteral("Editor"));
    setCentralWidget(m_editor);
    configureEditor();

    // Step 0 proof: the text comes from the Rust core, which gets the lexer
    // count from Lexilla through C++.
    const rust::String banner = editor_core::core_banner(GetLexerCount());
    statusBar()->addPermanentWidget(new QLabel(toQString(banner), this));

    m_editor->setFocus();
}

void MainWindow::configureEditor()
{
    m_editor->send(SCI_SETCODEPAGE, SC_CP_UTF8);
    m_editor->sends(SCI_STYLESETFONT, STYLE_DEFAULT, kEditorFont);
    m_editor->send(SCI_STYLESETSIZE, STYLE_DEFAULT, kEditorFontSize);
    m_editor->send(SCI_STYLECLEARALL);

    const sptr_t marginWidth = m_editor->sends(SCI_TEXTWIDTH, STYLE_LINENUMBER, "_9999");
    m_editor->send(SCI_SETMARGINWIDTHN, kLineNumberMargin, marginWidth);
}
