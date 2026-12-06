#include "MainWindow.h"

#include "Commands.h"
#include "DocumentManager.h"
#include "DocumentTabBar.h"
#include "EditCommands.h"
#include "EditorStatus.h"
#include "EditorStatusBar.h"
#include "EditorWidget.h"
#include "FileController.h"
#include "Languages.h"
#include "MacroController.h"
#include "generated/CommandIds.h"

#ifdef EDITOR_TEST_HOOKS
#include "TestHooks.h"
#endif
#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#include "WasmFiles.h"
#endif

#include <Scintilla.h>

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QClipboard>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSysInfo>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <array>
#include <cstdint>
#include <utility>

namespace {

const char *const kEditorFont = "DejaVu Sans Mono"; // bundled with Qt for WebAssembly
constexpr int kEditorFontSize = 11;
constexpr int kTabWidth = 4;
constexpr int kLineNumberMargin = 0;
constexpr int kMinLineNumberDigits = 4;
// Guessing the language of pasted text: shorter pastes are left alone, and
// the Rust core looks at no more than the start of a long one.
constexpr qsizetype kMinDetectionLength = 10;
constexpr qsizetype kDetectionSampleSize = 64 * 1024;

// Toolbar and tab strip geometry measured from Notepad++ at 100 % scaling.
constexpr int kToolBarIconSize = 16;
constexpr int kToolBarHeight = 24;
constexpr int kToolButtonWidth = 23;
constexpr int kToolButtonHeight = 22;
constexpr int kTabStripLeftMargin = 4;

// Scintilla colours are 0xBBGGRR. These match Notepad++'s default theme.
constexpr int kLineNumberForeground = 0x808080;
constexpr int kLineNumberBackground = 0xE4E4E4;

// Colours measured from Notepad++ on Windows.
const QColor kBarBackground(0xFF, 0xFF, 0xFF);
const QColor kToolBarEdge(0xDC, 0xDC, 0xDC);
const QColor kTabStripBackground(0xF0, 0xF0, 0xF0);

// The Encoding menu entry that stands for each file encoding.
const std::array<std::pair<editor_core::FileEncoding, int>, 5> kEncodingCommands = {{
    {editor_core::FileEncoding::Ansi, cmd::IDM_FORMAT_ANSI},
    {editor_core::FileEncoding::Utf8, cmd::IDM_FORMAT_AS_UTF_8},
    {editor_core::FileEncoding::Utf8Bom, cmd::IDM_FORMAT_UTF_8},
    {editor_core::FileEncoding::Utf16BeBom, cmd::IDM_FORMAT_UTF_16BE},
    {editor_core::FileEncoding::Utf16LeBom, cmd::IDM_FORMAT_UTF_16LE},
}};

// Line endings for new documents, and for files that have none yet: those of
// the system the app runs on, which in a browser is the browser's system.
editor_core::EolMode defaultEol()
{
#ifdef Q_OS_WASM
    const QByteArray platform = wasm_browser::platformName().toUtf8();
#else
    const QByteArray platform = QSysInfo::kernelType().toUtf8();
#endif
    return editor_core::default_eol_mode(rust::Str(platform.constData(), static_cast<std::size_t>(platform.size())));
}

// The same as Scintilla's line-ending mode.
int defaultEolMode()
{
    return defaultEol() == editor_core::EolMode::Windows ? SC_EOL_CRLF : SC_EOL_LF;
}

// A visit starts with a text about the app in its first document, unless the
// page's address says otherwise ("?welcome=0").
bool startsWithWelcomeText()
{
#ifdef Q_OS_WASM
    return wasm_browser::urlParameter(QStringLiteral("welcome")) != QLatin1String("0");
#else
    return true;
#endif
}

QByteArray welcomeText()
{
    const rust::String text = editor_core::welcome_text(defaultEol());
    return QByteArray(text.data(), static_cast<qsizetype>(text.size()));
}

// The app's name; the Rust core holds it, next to the menu texts that use it.
QString appName()
{
    const rust::String name = editor_core::app_name();
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

QString appVersion()
{
    const rust::String version = editor_core::app_version();
    return QString::fromUtf8(version.data(), static_cast<qsizetype>(version.size()));
}

void fillWith(QWidget *widget, const QColor &colour)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::Window, colour);
    palette.setColor(QPalette::Button, colour);
    widget->setPalette(palette);
    widget->setAutoFillBackground(true);
}

QToolButton *menuBarButton(const QString &text, const QString &toolTip, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_editor(new EditorWidget(this))
    , m_statusBar(new EditorStatusBar(this))
    , m_commands(new Commands(this))
    , m_toolBar(new QToolBar(this))
    , m_tabBar(new DocumentTabBar(this))
{
    // Menu bar and toolbar, both white as in Notepad++.
    fillWith(menuBar(), kBarBackground);
    m_commands->buildMenuBar(menuBar());
    buildMenuBarButtons();

    m_toolBar->setMovable(false);
    m_toolBar->setFloatable(false);
    m_toolBar->setIconSize(QSize(kToolBarIconSize, kToolBarIconSize));
    m_toolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_toolBar->setContextMenuPolicy(Qt::PreventContextMenu);
    m_toolBar->setStyleSheet(QStringLiteral(
        "QToolBar { background: #FFFFFF; border: none; padding: 0px 0px 0px 3px; spacing: 0px; }"));
    m_toolBar->setFixedHeight(kToolBarHeight);
    m_commands->buildToolBar(m_toolBar);
    for (QAction *action : m_toolBar->actions()) {
        if (QWidget *button = m_toolBar->widgetForAction(action); button && !action->isSeparator())
            button->setFixedSize(kToolButtonWidth, kToolButtonHeight);
    }
    addToolBar(Qt::TopToolBarArea, m_toolBar);

    // The tab bar belongs to the document area, below a thin line that ends
    // the toolbar. The tabs start a few pixels in from the window edge.
    auto *toolBarEdge = new QFrame(this);
    toolBarEdge->setFixedHeight(1);
    fillWith(toolBarEdge, kToolBarEdge);

    auto *tabStrip = new QWidget(this);
    fillWith(tabStrip, kTabStripBackground);
    auto *tabStripLayout = new QHBoxLayout(tabStrip);
    tabStripLayout->setContentsMargins(kTabStripLeftMargin, 0, 0, 0);
    tabStripLayout->setSpacing(0);
    tabStripLayout->addWidget(m_tabBar);

    auto *documentArea = new QWidget(this);
    auto *documentLayout = new QVBoxLayout(documentArea);
    documentLayout->setContentsMargins(0, 0, 0, 0);
    documentLayout->setSpacing(0);
    documentLayout->addWidget(toolBarEdge);
    documentLayout->addWidget(tabStrip);
    documentLayout->addWidget(m_editor, 1);
    setCentralWidget(documentArea);
    setStatusBar(m_statusBar);

    configureEditor();
    m_documents = new DocumentManager(
            m_editor, m_tabBar, [this] { configureDocument(); },
            [this](int language) { languages::attachLexer(*m_editor, language); }, this);
    // Before the editor's changes are listened to below: this text is not
    // something the user pasted, whose language would be worth guessing.
    if (startsWithWelcomeText())
        m_documents->fillNewDocument(m_documents->currentId(), welcomeText());
    m_files = new FileController(m_documents, this, m_editor, this);
    connect(m_tabBar, &DocumentTabBar::closeRequested, this, [this](int tabIndex) { m_files->requestCloseTab(tabIndex); });
    connect(m_tabBar, &DocumentTabBar::newTabRequested, this, [this] { m_documents->newDocument(); });
    registerCommands();
    m_editCommands = new EditCommands(
            m_editor, m_documents, m_commands, [this](const QString &title, const QString &text) { showNotice(title, text); }, this);
    connect(m_editCommands, &EditCommands::stateChanged, this, [this] { refreshUi(); });
    m_macros = new MacroController(m_editor, m_documents, m_commands, this, this);

    // Scintilla reports changes of content, caret or selection here, and also
    // every scroll step, which changes nothing the bars show.
    connect(m_editor, &ScintillaEditBase::updateUi, this, [this](Scintilla::Update updated) {
        constexpr int relevant = static_cast<int>(Scintilla::Update::Content) | static_cast<int>(Scintilla::Update::Selection);
        if ((static_cast<int>(updated) & relevant) != 0)
            refreshUi();
    });
    // Text put into an empty document in one go, which is what a paste is.
    connect(m_editor, &ScintillaEditBase::modified, this,
            [this](Scintilla::ModificationFlags type, Scintilla::Position, Scintilla::Position length,
                   Scintilla::Position, const QByteArray &text) {
                constexpr int pastedByUser = static_cast<int>(Scintilla::ModificationFlags::InsertText)
                        | static_cast<int>(Scintilla::ModificationFlags::User);
                if ((static_cast<int>(type) & pastedByUser) == pastedByUser)
                    detectLanguageOfInsertedText(static_cast<qsizetype>(length), text);
            });
    // A document can also become saved or unsaved without its text changing.
    connect(m_editor, &ScintillaEditBase::savePointChanged, this, [this] { refreshUi(); });
    connect(m_editor, &ScintillaEditBase::zoom, this, [this] { updateLineNumberMargin(); });
    connect(m_documents, &DocumentManager::changed, this, [this] { refreshUi(); });
    refreshUi();

#ifdef EDITOR_TEST_HOOKS
    test_hooks::install({m_editor, m_statusBar, m_commands, menuBar(), m_toolBar, m_tabBar, m_documents,
                         m_newButton, m_listButton, m_closeButton});
#endif
#ifdef Q_OS_WASM
    qApp->installEventFilter(this);
#endif

    m_editor->setFocus();
}

// A greyed-out command does not react to its shortcut, and the key would then
// fall through to the browser: Ctrl+S with nothing to save would open the
// browser's "save page" dialog, Ctrl+R would reload the page. The shortcuts of
// working commands therefore stay with the app whether or not they can run.
bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
#ifdef Q_OS_WASM
    if (event->type() == QEvent::KeyPress
        && m_commands->ownsShortcut(QKeySequence(static_cast<QKeyEvent *>(event)->keyCombination()))) {
        wasm_browser::cancelBrowserDefaultForCurrentKey();
    }
#endif
    return QMainWindow::eventFilter(watched, event);
}

// The three buttons at the right end of Notepad++'s menu bar: new document,
// list of open documents, close document.
void MainWindow::buildMenuBarButtons()
{
    auto *corner = new QWidget(menuBar());
    auto *layout = new QHBoxLayout(corner);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(6);

    // A plain plus sign: the bundled fonts lack Notepad++'s full-width one.
    m_newButton = menuBarButton(QStringLiteral("+"), tr("New"), corner);
    m_listButton = menuBarButton(QStringLiteral("▼"), tr("Open documents"), corner);
    m_closeButton = menuBarButton(QStringLiteral("✕"), tr("Close"), corner);
    for (QToolButton *button : {m_newButton, m_listButton, m_closeButton})
        layout->addWidget(button);

    connect(m_newButton, &QToolButton::clicked, this, [this] { m_documents->newDocument(); });
    connect(m_closeButton, &QToolButton::clicked, this, [this] { m_files->requestCloseCurrent(); });
    connect(m_listButton, &QToolButton::clicked, this, [this] {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        fillDocumentList(menu, false);
        // The button is at the window's right edge, so the list hangs to its left.
        const int left = m_listButton->width() - menu->sizeHint().width();
        menu->popup(m_listButton->mapToGlobal(QPoint(left, m_listButton->height())));
    });

    menuBar()->setCornerWidget(corner, Qt::TopRightCorner);
}

void MainWindow::registerCommands()
{
    using editor_core::CloseScope;
    const auto editorCommand = [this](int id, unsigned int message, uptr_t wParam = 0) {
        m_commands->setHandler(id, [this, message, wParam] { m_editor->send(message, wParam); });
    };

    // File
    m_commands->setHandler(cmd::IDM_FILE_NEW, [this] { m_documents->newDocument(); });
    m_commands->setHandler(cmd::IDM_FILE_OPEN, [this] { m_files->open(); });
    m_commands->setHandler(cmd::IDM_FILE_RELOAD, [this] { m_files->reload(); });
    m_commands->setHandler(cmd::IDM_FILE_SAVE, [this] { m_files->save(); });
    m_commands->setHandler(cmd::IDM_FILE_SAVEAS, [this] { m_files->saveAs(); });
    m_commands->setHandler(cmd::IDM_FILE_SAVECOPYAS, [this] { m_files->saveCopyAs(); });
    m_commands->setHandler(cmd::IDM_FILE_SAVEALL, [this] { m_files->saveAll(); });
    m_commands->setHandler(cmd::IDM_FILE_RENAME, [this] { m_files->rename(); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSE, [this] { m_files->requestCloseCurrent(); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSEALL, [this] { m_files->requestClose(CloseScope::All); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSEALL_BUT_CURRENT, [this] { m_files->requestClose(CloseScope::AllButActive); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSEALL_TOLEFT, [this] { m_files->requestClose(CloseScope::ToLeft); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSEALL_TORIGHT, [this] { m_files->requestClose(CloseScope::ToRight); });
    m_commands->setHandler(cmd::IDM_FILE_CLOSEALL_UNCHANGED, [this] { m_files->requestClose(CloseScope::Unchanged); });

    // Edit
    editorCommand(cmd::IDM_EDIT_UNDO, SCI_UNDO);
    editorCommand(cmd::IDM_EDIT_REDO, SCI_REDO);
    editorCommand(cmd::IDM_EDIT_CUT, SCI_CUT);
    editorCommand(cmd::IDM_EDIT_COPY, SCI_COPY);
    editorCommand(cmd::IDM_EDIT_DELETE, SCI_CLEAR);
    editorCommand(cmd::IDM_EDIT_SELECTALL, SCI_SELECTALL);
    m_commands->setHandler(cmd::IDM_EDIT_PASTE, [this] { paste(); });

    // View
    editorCommand(cmd::IDM_VIEW_ZOOMIN, SCI_ZOOMIN);
    editorCommand(cmd::IDM_VIEW_ZOOMOUT, SCI_ZOOMOUT);
    editorCommand(cmd::IDM_VIEW_ZOOMRESTORE, SCI_SETZOOM, 0);
    for (int toggle : {cmd::IDM_VIEW_WRAP, cmd::IDM_VIEW_ALL_CHARACTERS, cmd::IDM_VIEW_INDENT_GUIDE})
        m_commands->setCheckable(toggle);
    m_commands->setHandler(cmd::IDM_VIEW_WRAP, [this] {
        m_editor->send(SCI_SETWRAPMODE, m_editor->send(SCI_GETWRAPMODE) == SC_WRAP_NONE ? SC_WRAP_WORD : SC_WRAP_NONE);
        refreshCommandStates();
    });
    m_commands->setHandler(cmd::IDM_VIEW_ALL_CHARACTERS, [this] {
        const bool show = m_editor->send(SCI_GETVIEWWS) == SCWS_INVISIBLE;
        m_editor->send(SCI_SETVIEWWS, show ? SCWS_VISIBLEALWAYS : SCWS_INVISIBLE);
        m_editor->send(SCI_SETVIEWEOL, show);
        refreshCommandStates();
    });
    m_commands->setHandler(cmd::IDM_VIEW_INDENT_GUIDE, [this] {
        m_editor->send(SCI_SETINDENTATIONGUIDES,
                       m_editor->send(SCI_GETINDENTATIONGUIDES) == SC_IV_NONE ? SC_IV_LOOKBOTH : SC_IV_NONE);
        refreshCommandStates();
    });
    m_commands->setHandler(cmd::IDM_VIEW_TAB_NEXT, [this] { m_documents->activateNext(); });
    m_commands->setHandler(cmd::IDM_VIEW_TAB_PREV, [this] { m_documents->activatePrevious(); });

    // Window: the open documents are listed below the fixed entries.
    if (QMenu *windowMenu = m_commands->topLevelMenu(QStringLiteral("Window"))) {
        if (QAction *placeholder = m_commands->action(cmd::IDM_WINDOW_MRU_FIRST))
            placeholder->setVisible(false);
        const QList<QAction *> fixedEntries = windowMenu->actions();
        connect(windowMenu, &QMenu::aboutToShow, this, [this, windowMenu, fixedEntries] {
            for (QAction *entry : windowMenu->actions()) {
                if (!fixedEntries.contains(entry))
                    delete entry;
            }
            fillDocumentList(windowMenu, true);
        });
    }

    // ?
    m_commands->setHandler(cmd::IDM_ABOUT, [this] { showAbout(); });

    // Shown as the current choice although choosing another does not work yet.
    for (const auto &[encoding, command] : kEncodingCommands)
        m_commands->setCheckable(command);

    // Language: "None (Normal Text)" and the languages the Rust core knows.
    for (const std::uint32_t command : editor_core::language_commands()) {
        const int language = static_cast<int>(command);
        m_languageCommands.append(language);
        m_commands->setCheckable(language);
        m_commands->setHandler(language, [this, language] { m_documents->chooseLanguage(m_documents->currentId(), language); });
    }
    m_commands->setExclusive(m_languageCommands);
}

void MainWindow::configureEditor()
{
    m_editor->sends(SCI_STYLESETFONT, STYLE_DEFAULT, kEditorFont);
    m_editor->send(SCI_STYLESETSIZE, STYLE_DEFAULT, kEditorFontSize);
    applyStyles(cmd::IDM_LANG_TEXT);

    // Size the horizontal scroll bar to the longest line seen instead of
    // Scintilla's fixed 2000 pixels, so it only appears when a line needs it.
    m_editor->send(SCI_SETSCROLLWIDTH, 1);
    m_editor->send(SCI_SETSCROLLWIDTHTRACKING, 1);

    updateLineNumberMargin();

#ifdef Q_OS_WASM
    // Scintilla's built-in context menu and its drag-and-drop of selected text
    // both wait in a nested event loop (QMenu::exec, QDrag::exec). Qt for
    // WebAssembly cannot run one without Asyncify, so both are switched off.
    m_editor->send(SCI_USEPOPUP, SC_POPUP_NEVER);
    m_editor->send(SCI_SETDRAGDROPENABLED, 0);
    // Dropping text or files onto the editor is not supported yet either:
    // Scintilla's Qt 6 drop code is unfinished (it asserts in debug builds)
    // and nothing here handles dropped files.
    m_editor->setAcceptDrops(false);
    // Shift+Insert is a paste key for the browser as well, and only the
    // browser's paste carries the real clipboard text. Scintilla's own
    // binding would paste Qt's last known text first, giving two pastes.
    m_editor->send(SCI_CLEARCMDKEY, SCK_INSERT | (SCMOD_SHIFT << 16));
#endif
}

// The editor's text styles: every style starts as the default one, then come
// the line numbers and the colours of the language. The styles belong to the
// editor while each document has its own language, so they are set again
// when a document in another language is shown.
void MainWindow::applyStyles(int language)
{
    m_editor->send(SCI_STYLECLEARALL);
    m_editor->send(SCI_STYLESETFORE, STYLE_LINENUMBER, kLineNumberForeground);
    m_editor->send(SCI_STYLESETBACK, STYLE_LINENUMBER, kLineNumberBackground);
    languages::applyStyles(*m_editor, language);
    m_styledLanguage = language;
}

// Text pasted into a new, empty document may show what language it is, so
// that the user does not have to pick it from the Language menu.
void MainWindow::detectLanguageOfInsertedText(qsizetype length, const QByteArray &text)
{
    // Typing arrives a character at a time; only text that came in one piece
    // and makes up the whole document is looked at.
    const int id = m_documents->currentId();
    if (length < kMinDetectionLength || m_editor->send(SCI_GETLENGTH) != length || !m_documents->wantsLanguageDetection(id))
        return;

    // Scintilla reports the insertion while it is still making it, when the
    // document's lexer must not be changed, and the bytes it hands over do not
    // outlive the report: the start of the text is copied and looked at later.
    const QByteArray sample(text.constData(), qMin(text.size(), kDetectionSampleSize));
    QTimer::singleShot(0, this, [this, id, sample] {
        if (!m_documents->wantsLanguageDetection(id))
            return;
        const auto bytes = rust::Slice<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(sample.constData()),
                                                           static_cast<std::size_t>(sample.size()));
        const int language = static_cast<int>(editor_core::detect_language(bytes));
        if (language != cmd::IDM_LANG_TEXT)
            m_documents->setDetectedLanguage(id, language);
    });
}

// Settings Scintilla stores in the document rather than in the editor widget.
void MainWindow::configureDocument()
{
    static const int eolMode = defaultEolMode();
    m_editor->send(SCI_SETCODEPAGE, SC_CP_UTF8);
    m_editor->send(SCI_SETTABWIDTH, kTabWidth);
    // A file that is opened replaces this with the line endings it has.
    m_editor->send(SCI_SETEOLMODE, static_cast<uptr_t>(eolMode));
}

// Digits the line-number margin has to show: those of the last line number,
// and never fewer than four.
int MainWindow::lineNumberDigits() const
{
    return qMax(kMinLineNumberDigits, static_cast<int>(QByteArray::number(static_cast<qlonglong>(m_editor->send(SCI_GETLINECOUNT))).size()));
}

// The margin is sized in pixels, so it has to follow the zoom level as well
// as the number of lines.
void MainWindow::updateLineNumberMargin()
{
    m_lineNumberDigits = lineNumberDigits();
    const QByteArray widest = QByteArray("_") + QByteArray(m_lineNumberDigits, '9');
    const sptr_t width = m_editor->sends(SCI_TEXTWIDTH, STYLE_LINENUMBER, widest.constData());
    m_editor->send(SCI_SETMARGINWIDTHN, kLineNumberMargin, width);
}

void MainWindow::refreshUi()
{
    if (const int language = m_documents->language(m_documents->currentId()); language != m_styledLanguage)
        applyStyles(language);
    if (lineNumberDigits() != m_lineNumberDigits)
        updateLineNumberMargin();
    m_documents->refreshModifiedState();
    refreshStatusBar();
    refreshCommandStates();
    refreshTitle();
}

void MainWindow::refreshStatusBar()
{
    const int current = m_documents->currentId();
    m_statusBar->showTexts(statusBarTexts(*m_editor, m_documents->encoding(current), m_documents->language(current)));
}

void MainWindow::refreshCommandStates()
{
    const bool hasSelection = m_editor->send(SCI_GETSELECTIONEMPTY) == 0;
    m_commands->setEnabled(cmd::IDM_EDIT_UNDO, m_editor->send(SCI_CANUNDO) != 0);
    m_commands->setEnabled(cmd::IDM_EDIT_REDO, m_editor->send(SCI_CANREDO) != 0);
    m_commands->setEnabled(cmd::IDM_EDIT_CUT, hasSelection);
    m_commands->setEnabled(cmd::IDM_EDIT_COPY, hasSelection);
    m_commands->setEnabled(cmd::IDM_EDIT_DELETE, hasSelection);
    m_editCommands->refreshStates();

    // Like Notepad++, Save is only offered for a document with changes.
    const int currentId = m_documents->currentId();
    const bool anyModified = m_documents->anyModified();
    m_commands->setEnabled(cmd::IDM_FILE_SAVE, m_documents->isModified(currentId));
    // Save All saves what can be saved in place; with nothing of that kind it
    // would do nothing, so it is not offered.
    m_commands->setEnabled(cmd::IDM_FILE_SAVEALL, m_documents->anyModifiedWithFile());
    m_commands->setEnabled(cmd::IDM_FILE_RELOAD, m_documents->fileId(currentId) != 0);
    m_commands->setEnabled(cmd::IDM_FILE_RENAME, m_documents->isUntitled(currentId));
    // The ticks in the Encoding and Language menus only move when the
    // document's encoding or language does, not on every key press.
    if (const int encoding = static_cast<int>(m_documents->encoding(currentId)); encoding != m_tickedEncoding) {
        for (const auto &[candidate, command] : kEncodingCommands)
            m_commands->setChecked(command, static_cast<int>(candidate) == encoding);
        m_tickedEncoding = encoding;
    }
    if (const int language = m_documents->language(currentId); language != m_tickedLanguage) {
        for (const int candidate : std::as_const(m_languageCommands))
            m_commands->setChecked(candidate, candidate == language);
        m_tickedLanguage = language;
    }
#ifdef Q_OS_WASM
    // The browser asks before the page is left while changes are unsaved.
    if (anyModified != m_unsavedWarning) {
        m_unsavedWarning = anyModified;
        wasm_files::setUnsavedWarning(anyModified);
    }
#endif

    const int count = m_documents->count();
    const int current = m_documents->currentIndex();
    m_commands->setEnabled(cmd::IDM_FILE_CLOSEALL_BUT_CURRENT, count > 1);
    m_commands->setEnabled(cmd::IDM_FILE_CLOSEALL_TOLEFT, current > 0);
    m_commands->setEnabled(cmd::IDM_FILE_CLOSEALL_TORIGHT, current < count - 1);
    m_commands->setEnabled(cmd::IDM_VIEW_TAB_NEXT, count > 1);
    m_commands->setEnabled(cmd::IDM_VIEW_TAB_PREV, count > 1);

    m_commands->setChecked(cmd::IDM_VIEW_WRAP, m_editor->send(SCI_GETWRAPMODE) != SC_WRAP_NONE);
    m_commands->setChecked(cmd::IDM_VIEW_ALL_CHARACTERS, m_editor->send(SCI_GETVIEWWS) != SCWS_INVISIBLE);
    m_commands->setChecked(cmd::IDM_VIEW_INDENT_GUIDE, m_editor->send(SCI_GETINDENTATIONGUIDES) != SC_IV_NONE);
}

// "new 1 - RustPad++", with a leading star while the document has unsaved changes.
void MainWindow::refreshTitle()
{
    const int current = m_documents->currentId();
    if (current == 0)
        return;
    const QString title = QStringLiteral("%1%2 - %3")
            .arg(m_documents->isModified(current) ? QStringLiteral("*") : QString(),
                 m_documents->title(current), appName());
    if (title == windowTitle())
        return;
    setWindowTitle(title);
#ifdef Q_OS_WASM
    wasm_browser::setPageTitle(title);
#endif
}

void MainWindow::fillDocumentList(QMenu *menu, bool numbered)
{
    for (int tab = 0; tab < m_documents->count(); ++tab) {
        const int id = m_documents->idAt(tab);
        QString text = m_documents->title(id).replace(QLatin1Char('&'), QLatin1String("&&"));
        if (numbered)
            text = (tab < 9 ? QStringLiteral("&%1: %2") : QStringLiteral("%1: %2")).arg(tab + 1).arg(text);
        QAction *entry = menu->addAction(text, this, [this, id] { m_documents->activate(id); });
        entry->setCheckable(true);
        entry->setChecked(tab == m_documents->currentIndex());
    }
}

void MainWindow::paste()
{
#ifdef Q_OS_WASM
    // Without a Ctrl+V key press the browser hands over nothing by itself, so
    // the text is fetched first and then pasted through Scintilla as usual.
    // The answer can take a while when the browser asks for permission first.
    const int document = m_documents->currentId();
    wasm_browser::readClipboardText([this, document](const QString &text) {
        // The text was meant for the document shown when Paste was chosen, and
        // not for one that sits behind a dialog opened in the meantime.
        if (m_documents->currentId() != document || QApplication::activeModalWidget())
            return;
        if (text.isNull()) {
            // Pasting what Qt last saw instead could insert long outdated text.
            showNotice(tr("Paste"), tr("The browser did not allow this page to read the clipboard.\n"
                                       "Press Ctrl+V to paste instead."));
            return;
        }
        QGuiApplication::clipboard()->setText(text);
        // The command that asked for this has long returned, so a macro
        // being recorded has to be told that this paste is the user's.
        m_macros->beginUserAction();
        m_editor->send(SCI_PASTE);
        m_macros->endUserAction();
        m_editor->setFocus();
    });
#else
    m_editor->send(SCI_PASTE);
#endif
}

void MainWindow::showAbout()
{
    showNotice(tr("About %1").arg(appName()),
               tr("%1\n"
                  "Version %2\n\n"
                  "A text editor for the browser in the style of Notepad++. It is an independent project and not "
                  "part of Notepad++.\n\n"
                  "Built with Qt, Scintilla and Lexilla, with its logic in Rust, and compiled to WebAssembly. "
                  "The menu structure and the icons come from Notepad++.\n"
                  "Licensed under the GNU General Public License, version 3.")
                       .arg(appName(), appVersion()));
}

// A message with an OK button. It is opened without blocking: Qt for
// WebAssembly cannot wait in a nested event loop.
void MainWindow::showNotice(const QString &title, const QString &text)
{
    auto *box = new QMessageBox(QMessageBox::Information, title, text, QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    connect(box, &QMessageBox::finished, this, [this] { m_editor->setFocus(); });
    box->open();
}
