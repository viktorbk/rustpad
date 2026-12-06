#include "MacroController.h"

#include "Commands.h"
#include "DialogFocus.h"
#include "DocumentManager.h"
#include "EditorWidget.h"
#include "generated/CommandIds.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QHeaderView>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QShortcut>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cstdint>
#include <string>

namespace {

// Notepad++ sets this cursor while it records. It is none Scintilla knows, so
// the mouse pointer over the text turns from the text cursor into the arrow.
constexpr int kRecordingCursor = 9;

editor_core::EolMode eolMode(sptr_t scintillaEolMode)
{
    switch (scintillaEolMode) {
    case SC_EOL_CRLF:
        return editor_core::EolMode::Windows;
    case SC_EOL_CR:
        return editor_core::EolMode::Macintosh;
    default:
        return editor_core::EolMode::Unix;
    }
}

rust::Slice<const std::uint8_t> bytesOf(const QByteArray &bytes)
{
    return {reinterpret_cast<const std::uint8_t *>(bytes.constData()), static_cast<std::size_t>(bytes.size())};
}

std::string toString(const rust::Vec<std::uint8_t> &bytes)
{
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

QString toQString(const rust::String &text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

#ifdef Q_OS_WASM
// Under this name the browser keeps the saved macros for the site.
const char *const kStorageKey = "rustpad.macros";
#endif

// The Qt key for a Windows key code, as saved macros hold their shortcut.
int qtKey(std::uint32_t key)
{
    if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z'))
        return static_cast<int>(key); // the same numbers in both
    if (key >= 0x70 && key <= 0x7B)
        return Qt::Key_F1 + static_cast<int>(key - 0x70);
    switch (key) {
    case 0x08: return Qt::Key_Backspace;
    case 0x09: return Qt::Key_Tab;
    case 0x0D: return Qt::Key_Return;
    case 0x1B: return Qt::Key_Escape;
    case 0x20: return Qt::Key_Space;
    case 0x21: return Qt::Key_PageUp;
    case 0x22: return Qt::Key_PageDown;
    case 0x23: return Qt::Key_End;
    case 0x24: return Qt::Key_Home;
    case 0x25: return Qt::Key_Left;
    case 0x26: return Qt::Key_Up;
    case 0x27: return Qt::Key_Right;
    case 0x28: return Qt::Key_Down;
    case 0x2D: return Qt::Key_Insert;
    case 0x2E: return Qt::Key_Delete;
    default: return 0;
    }
}

QKeySequence keySequence(const editor_core::SavedMacro &saved)
{
    const int key = qtKey(saved.key);
    if (key == 0)
        return QKeySequence();
    Qt::KeyboardModifiers modifiers;
    modifiers.setFlag(Qt::ControlModifier, saved.ctrl);
    modifiers.setFlag(Qt::AltModifier, saved.alt);
    modifiers.setFlag(Qt::ShiftModifier, saved.shift);
    return QKeySequence(QKeyCombination(modifiers, static_cast<Qt::Key>(key)));
}

QString shortcutText(const editor_core::SavedMacro &saved)
{
    return toQString(editor_core::shortcut_text(saved.ctrl, saved.alt, saved.shift, saved.key));
}

// A message or a question that does not block: Qt for WebAssembly cannot
// wait in a nested event loop. `yes` runs if the question is answered Yes.
void showBox(QWidget *parent, QMessageBox::Icon icon, const QString &title, const QString &text, std::function<void()> yes = {})
{
    const auto buttons = yes ? QMessageBox::Yes | QMessageBox::No : QMessageBox::StandardButtons(QMessageBox::Ok);
    auto *box = new QMessageBox(icon, title, text, buttons, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    if (yes) {
        box->setDefaultButton(QMessageBox::Yes);
        box->setEscapeButton(QMessageBox::No);
    }
    new DialogFocus(box);
    QObject::connect(box, &QMessageBox::finished, parent, [yes = std::move(yes)](int button) {
        if (yes && button == QMessageBox::Yes)
            yes();
    });
    box->open();
}

} // namespace

MacroController::MacroController(EditorWidget *editor, DocumentManager *documents, Commands *commands, QWidget *window,
                                 QObject *parent)
    : QObject(parent)
    , m_editor(editor)
    , m_documents(documents)
    , m_commands(commands)
    , m_window(window)
{
    connect(m_editor, &ScintillaEditBase::macroRecord, this, &MacroController::recordMessage);
    connect(m_commands, &Commands::aboutToRun, this, &MacroController::commandStarting);
    connect(m_commands, &Commands::finished, this, &MacroController::commandFinished);

    // Undo and Redo by key are no actions Scintilla reports while recording,
    // but it does say when a change is the last of an undo or a redo.
    connect(m_editor, &ScintillaEditBase::modified, this, [this](Scintilla::ModificationFlags type) {
        const int flags = static_cast<int>(type);
        if ((flags & static_cast<int>(Scintilla::ModificationFlags::LastStepInUndoRedo)) == 0 || !recordsEditorActions())
            return;
        if (flags & static_cast<int>(Scintilla::ModificationFlags::Undo))
            editor_core::macro_record_command(m_steps, cmd::IDM_EDIT_UNDO);
        else if (flags & static_cast<int>(Scintilla::ModificationFlags::Redo))
            editor_core::macro_record_command(m_steps, cmd::IDM_EDIT_REDO);
    });

    registerCommands();
    loadSavedMacros();
    rebuildMenu();

    // Notepad++'s key for starting and stopping a recording. It has no menu
    // entry of its own there either.
    auto *toggle = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R), m_window);
    connect(toggle, &QShortcut::activated, this, [this] { toggleRecording(); });

    refreshStates();
}

void MacroController::registerCommands()
{
    m_commands->setHandler(cmd::IDM_MACRO_STARTRECORDINGMACRO, [this] { toggleRecording(); });
    m_commands->setHandler(cmd::IDM_MACRO_STOPRECORDINGMACRO, [this] { toggleRecording(); });
    m_commands->setHandler(cmd::IDM_MACRO_PLAYBACKRECORDEDMACRO, [this] { run(1, m_steps); });
    m_commands->setHandler(cmd::IDM_MACRO_SAVECURRENTMACRO, [this] { saveCurrentMacro(); });
    m_commands->setHandler(cmd::IDM_MACRO_RUNMULTIMACRODLG, [this] { askHowOften(); });
}

void MacroController::refreshStates()
{
    const editor_core::MacroCommandStates states =
            editor_core::macro_command_states(m_recording, !m_steps.empty(), m_recordedIsSaved, !m_saved.empty());
    m_commands->setEnabled(cmd::IDM_MACRO_STARTRECORDINGMACRO, states.start);
    m_commands->setEnabled(cmd::IDM_MACRO_STOPRECORDINGMACRO, states.stop);
    m_commands->setEnabled(cmd::IDM_MACRO_PLAYBACKRECORDEDMACRO, states.playback);
    m_commands->setEnabled(cmd::IDM_MACRO_SAVECURRENTMACRO, states.save);
    m_commands->setEnabled(cmd::IDM_MACRO_RUNMULTIMACRODLG, states.run_multiple);
}

void MacroController::toggleRecording()
{
    if (m_playing)
        return;
    if (m_recording)
        stopRecording();
    else
        startRecording();
}

void MacroController::startRecording()
{
    m_steps.clear();
    m_recordedIsSaved = false;
    m_recording = true;
    m_editor->send(SCI_STARTRECORD);
    m_editor->send(SCI_SETCURSOR, kRecordingCursor);
    refreshStates();
    m_editor->setFocus();
}

void MacroController::stopRecording()
{
    m_editor->send(SCI_STOPRECORD);
    m_editor->send(SCI_SETCURSOR, static_cast<uptr_t>(SC_CURSORNORMAL));
    m_recording = false;
    refreshStates();
    m_editor->setFocus();
}

void MacroController::beginUserAction()
{
    ++m_userActions;
}

void MacroController::endUserAction()
{
    --m_userActions;
}

// Whether what reaches the editor right now is the user's doing and not yet
// recorded in another form.
bool MacroController::recordsEditorActions() const
{
    if (!m_recording || m_playing)
        return false;
    // Inside a command: yes, unless the command itself went into the macro.
    if (!m_runningCommands.isEmpty())
        return !m_runningCommands.contains(true);
    return m_editor->handlingInput() || m_userActions > 0;
}

void MacroController::recordMessage(Scintilla::Message message, Scintilla::uptr_t wParam, Scintilla::sptr_t lParam)
{
    if (!recordsEditorActions())
        return;

    const auto number = static_cast<std::uint32_t>(message);
    QByteArray text;
    if (message == Scintilla::Message::Paste) {
        // What is being pasted: Qt has just got it from the browser.
        text = QGuiApplication::clipboard()->text().toUtf8();
    } else if (editor_core::macro_message_carries_text(number) && lParam != 0) {
        const char *characters = reinterpret_cast<const char *>(lParam);
        // Add Text and Append Text say how long the text is; the others end
        // it with a zero.
        const bool counted = message == Scintilla::Message::AddText || message == Scintilla::Message::AppendText;
        text = counted ? QByteArray(characters, static_cast<qsizetype>(wParam)) : QByteArray(characters);
        lParam = 0;
    }
    const bool windowsEol = m_editor->send(SCI_GETEOLMODE) == SC_EOL_CRLF;
    editor_core::macro_record_message(m_steps, number, wParam, lParam, bytesOf(text), windowsEol);
}

void MacroController::commandStarting(int id)
{
    // A command run from inside a recorded one is part of that one.
    const bool recorded = m_recording && !m_playing && !m_runningCommands.contains(true)
            && editor_core::macro_record_command(m_steps, static_cast<std::uint32_t>(id));
    m_runningCommands.append(recorded);
}

void MacroController::commandFinished(int)
{
    if (!m_runningCommands.isEmpty())
        m_runningCommands.removeLast();
}

void MacroController::run(int times, const rust::Vec<editor_core::MacroStep> &steps)
{
    if (m_recording || m_playing || steps.empty())
        return;
    m_playing = true;

    const auto lineCount = [this] { return static_cast<std::int64_t>(m_editor->send(SCI_GETLINECOUNT)); };
    const auto caretLine = [this] {
        return static_cast<std::int64_t>(m_editor->send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(m_editor->send(SCI_GETCURRENTPOS))));
    };

    // Everything the runs change is one step for Undo, in each document they
    // touch: a macro can switch tabs or open a new document.
    QList<int> documentsInUndoAction;
    editor_core::RunUntilEof untilEndOfFile = editor_core::run_until_eof_start(lineCount(), caretLine());
    for (int runs = 1;; ++runs) {
        playOnce(steps, documentsInUndoAction);
        const bool again = times >= 0 ? runs < times : editor_core::run_until_eof_again(untilEndOfFile, lineCount(), caretLine());
        if (!again)
            break;
    }
    for (int id : std::as_const(documentsInUndoAction))
        m_documents->endUndoAction(id);

    m_playing = false;
    m_editor->setFocus();
}

void MacroController::playOnce(const rust::Vec<editor_core::MacroStep> &steps, QList<int> &documentsInUndoAction)
{
    for (const editor_core::MacroStep &step : steps) {
        const int document = m_documents->currentId();
        if (!documentsInUndoAction.contains(document)) {
            m_editor->send(SCI_BEGINUNDOACTION);
            documentsInUndoAction.append(document);
        }
        play(step);
    }
}

void MacroController::play(const editor_core::MacroStep &step)
{
    switch (step.kind) {
    case editor_core::MacroStepKind::Command:
        m_commands->run(static_cast<int>(step.message));
        break;
    case editor_core::MacroStepKind::TextMessage: {
        const std::string text = toString(step.text);
        const bool counted = step.message == SCI_ADDTEXT || step.message == SCI_APPENDTEXT;
        m_editor->send(step.message, counted ? text.size() : step.wparam, reinterpret_cast<sptr_t>(text.c_str()));
        break;
    }
    case editor_core::MacroStepKind::PastedText: {
        const rust::Vec<std::uint8_t> converted = editor_core::macro_pasted_text(
                rust::Slice<const std::uint8_t>(step.text.data(), step.text.size()), eolMode(m_editor->send(SCI_GETEOLMODE)));
        const std::string text = toString(converted);
        m_editor->send(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>(text.c_str()));
        break;
    }
    default:
        m_editor->send(step.message, step.wparam, step.lparam);
        break;
    }
}

// "Run a Macro Multiple Times": so many times, or until the end of the file.
// The dialog does not block: Qt for WebAssembly cannot wait in a nested event
// loop.
void MacroController::askHowOften()
{
    auto *dialog = new QDialog(m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Run a Macro Multiple Times"));
    // Wide enough for the title to show in full.
    dialog->setMinimumWidth(340);

    auto *macroBox = new QGroupBox(tr("Macro to run"), dialog);
    // The recorded macro, if there is one, then the saved ones; the item's
    // data is the saved macro's place in the list.
    auto *macroChoice = new QComboBox(macroBox);
    if (!m_steps.empty())
        macroChoice->addItem(tr("Current recorded macro"), -1);
    for (std::size_t index = 0; index < m_saved.size(); ++index)
        macroChoice->addItem(toQString(m_saved[index].name), static_cast<int>(index));
    auto *macroLayout = new QVBoxLayout(macroBox);
    macroLayout->addWidget(macroChoice);

    auto *timesChoice = new QRadioButton(tr("Run"), dialog);
    auto *times = new QSpinBox(dialog);
    times->setRange(1, 999999);
    times->setValue(m_times);
    times->setButtonSymbols(QAbstractSpinBox::NoButtons);
    times->setAlignment(Qt::AlignCenter);
    times->setFixedWidth(64);
    auto *timesRow = new QHBoxLayout;
    timesRow->addWidget(timesChoice);
    timesRow->addWidget(times);
    timesRow->addWidget(new QLabel(tr("times"), dialog));
    timesRow->addStretch();

    auto *untilEnd = new QRadioButton(tr("Run until the end of file"), dialog);
    (m_untilEndOfFile ? untilEnd : timesChoice)->setChecked(true);
    // Typing a number means "so many times".
    connect(times, &QSpinBox::valueChanged, timesChoice, [timesChoice] { timesChoice->setChecked(true); });

    auto *buttons = new QDialogButtonBox(dialog);
    QPushButton *runButton = buttons->addButton(tr("Run"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
    runButton->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    auto *layout = new QVBoxLayout(dialog);
    layout->addWidget(macroBox);
    layout->addLayout(timesRow);
    layout->addWidget(untilEnd);
    layout->addWidget(buttons);

    new DialogFocus(dialog);
    connect(dialog, &QDialog::finished, this, [this, macroChoice, times, untilEnd](int result) {
        m_editor->setFocus();
        if (result != QDialog::Accepted)
            return;
        m_times = times->value();
        m_untilEndOfFile = untilEnd->isChecked();
        const int saved = macroChoice->currentData().toInt();
        const bool isSaved = saved >= 0 && static_cast<std::size_t>(saved) < m_saved.size();
        run(m_untilEndOfFile ? -1 : m_times, isSaved ? m_saved[static_cast<std::size_t>(saved)].steps : m_steps);
    });
    dialog->open();
}

// Saved macros ---------------------------------------------------------------

void MacroController::loadSavedMacros()
{
#ifdef Q_OS_WASM
    // Nothing stored yet is a first visit; an empty list that was stored is
    // the user having deleted them all.
    const QString stored = wasm_browser::storedText(QLatin1String(kStorageKey));
    if (!stored.isNull()) {
        const QByteArray utf8 = stored.toUtf8();
        m_saved = editor_core::saved_macros_from_text(rust::Str(utf8.constData(), static_cast<std::size_t>(utf8.size())));
        return;
    }
#endif
    m_saved = editor_core::default_saved_macros();
}

void MacroController::savedMacrosChanged()
{
#ifdef Q_OS_WASM
    const bool stored = wasm_browser::storeText(QLatin1String(kStorageKey), toQString(editor_core::saved_macros_to_text(m_saved)));
    if (!stored && !m_storageWarned) {
        m_storageWarned = true;
        showBox(m_window, QMessageBox::Information, tr("Macro"),
                tr("The browser gives this page no storage.\nSaved macros last until the page is closed."));
    }
#endif
    rebuildMenu();
    refreshStates();
}

// The saved macros follow the fixed entries of the Macro menu, with the entry
// for changing and deleting them last, as in Notepad++.
void MacroController::rebuildMenu()
{
    qDeleteAll(m_menuEntries);
    m_menuEntries.clear();
    QMenu *menu = m_commands->topLevelMenu(QStringLiteral("Macro"));
    if (!menu || m_saved.empty())
        return;

    m_menuEntries.append(menu->addSeparator());
    for (std::size_t index = 0; index < m_saved.size(); ++index) {
        const editor_core::SavedMacro &saved = m_saved[index];
        QString text = toQString(saved.name).replace(QLatin1Char('&'), QLatin1String("&&"));
        if (const QString shortcut = shortcutText(saved); !shortcut.isEmpty())
            text += QLatin1Char('\t') + shortcut;
        QAction *entry = menu->addAction(text);
        if (const QKeySequence keys = keySequence(saved); !keys.isEmpty()) {
            entry->setShortcut(keys);
            entry->setShortcutContext(Qt::WindowShortcut);
        }
        connect(entry, &QAction::triggered, this, [this, index] {
            if (index < m_saved.size())
                run(1, m_saved[index].steps);
        });
        m_menuEntries.append(entry);
    }
    m_menuEntries.append(menu->addSeparator());
    QAction *manage = menu->addAction(tr("Modify Shortcut/Delete Macro..."));
    connect(manage, &QAction::triggered, this, [this] { manageSavedMacros(); });
    m_menuEntries.append(manage);
}

QString MacroController::shortcutProblem(const ShortcutDialog::Choice &choice, int ownIndex) const
{
    switch (editor_core::shortcut_problem(choice.ctrl, choice.alt, choice.shift, choice.key)) {
    case editor_core::ShortcutProblem::NeedsCtrlOrAlt:
        return tr("This key needs CTRL or ALT with it.");
    case editor_core::ShortcutProblem::KeptByBrowser:
        return tr("The browser keeps this key combination for itself.");
    case editor_core::ShortcutProblem::UnknownKey:
        return tr("This key cannot be used.");
    default:
        break;
    }
    // Two commands on one key would both stay silent.
    const QString shortcut = toQString(editor_core::shortcut_text(choice.ctrl, choice.alt, choice.shift, choice.key));
    if (shortcut.isEmpty())
        return QString();
    if (const QString command = m_commands->commandWithShortcut(shortcut); !command.isEmpty())
        return tr("%1 is the shortcut of \"%2\" already.").arg(shortcut, command);
    if (shortcut == QLatin1String("Ctrl+Shift+R"))
        return tr("%1 starts and stops recording already.").arg(shortcut);
    for (std::size_t index = 0; index < m_saved.size(); ++index) {
        if (static_cast<int>(index) != ownIndex && shortcutText(m_saved[index]) == shortcut)
            return tr("%1 is the shortcut of the macro \"%2\" already.").arg(shortcut, toQString(m_saved[index].name));
    }
    return QString();
}

// "Save Current Recorded Macro": asks for a name and a shortcut.
void MacroController::saveCurrentMacro()
{
    if (m_recording || m_playing || m_steps.empty() || m_recordedIsSaved)
        return;
    auto *dialog = new ShortcutDialog({}, [this](const ShortcutDialog::Choice &choice) { return shortcutProblem(choice, -1); }, m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        m_editor->setFocus();
        if (result != QDialog::Accepted)
            return;
        const ShortcutDialog::Choice choice = dialog->choice();
        const QByteArray name = choice.name.toUtf8();
        m_saved.push_back(editor_core::saved_macro(rust::Str(name.constData(), static_cast<std::size_t>(name.size())),
                                                   choice.ctrl, choice.alt, choice.shift, choice.key, m_steps));
        m_recordedIsSaved = true;
        savedMacrosChanged();
    });
    dialog->open();
}

// "Modify Shortcut/Delete Macro...": Notepad++ opens its Shortcut Mapper on
// the macros here. This is the part of it that deals with macros.
void MacroController::manageSavedMacros()
{
    auto *dialog = new QDialog(m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Modify Shortcut/Delete Macro"));
    dialog->setMinimumWidth(480);

    // Two columns, as the Shortcut Mapper has them.
    auto *list = new QTreeWidget(dialog);
    list->setHeaderLabels({tr("Name"), tr("Shortcut")});
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAllColumnsShowFocus(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // The shortcut column is as wide as its longest shortcut; the name gets the rest.
    list->header()->setSectionsMovable(false);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto *modify = new QPushButton(tr("Modify"), dialog);
    auto *remove = new QPushButton(tr("Delete"), dialog);
    auto *close = new QPushButton(tr("Close"), dialog);
    close->setDefault(true);

    const auto fill = [this, list, modify, remove](int selected) {
        list->clear();
        for (const editor_core::SavedMacro &saved : m_saved)
            new QTreeWidgetItem(list, {toQString(saved.name), shortcutText(saved)});
        const int count = list->topLevelItemCount();
        if (count > 0)
            list->setCurrentItem(list->topLevelItem(qMin(selected, count - 1)));
        modify->setEnabled(count > 0);
        remove->setEnabled(count > 0);
    };
    fill(0);
    const auto selectedRow = [list] { return list->indexOfTopLevelItem(list->currentItem()); };

    connect(modify, &QPushButton::clicked, dialog, [this, dialog, selectedRow, fill] {
        const int row = selectedRow();
        if (row < 0 || static_cast<std::size_t>(row) >= m_saved.size())
            return;
        const editor_core::SavedMacro &saved = m_saved[static_cast<std::size_t>(row)];
        const ShortcutDialog::Choice current{toQString(saved.name), saved.ctrl, saved.alt, saved.shift, saved.key};
        auto *shortcut = new ShortcutDialog(
                current, [this, row](const ShortcutDialog::Choice &choice) { return shortcutProblem(choice, row); }, dialog);
        shortcut->setAttribute(Qt::WA_DeleteOnClose);
        connect(shortcut, &QDialog::finished, dialog, [this, shortcut, row, fill](int result) {
            if (result != QDialog::Accepted || static_cast<std::size_t>(row) >= m_saved.size())
                return;
            const ShortcutDialog::Choice choice = shortcut->choice();
            editor_core::SavedMacro &changed = m_saved[static_cast<std::size_t>(row)];
            changed.name = rust::String(choice.name.toStdString());
            changed.ctrl = choice.ctrl;
            changed.alt = choice.alt;
            changed.shift = choice.shift;
            changed.key = choice.key;
            savedMacrosChanged();
            fill(row);
        });
        shortcut->open();
    });
    connect(remove, &QPushButton::clicked, dialog, [this, dialog, selectedRow, fill] {
        const int row = selectedRow();
        if (row < 0 || static_cast<std::size_t>(row) >= m_saved.size())
            return;
        showBox(dialog, QMessageBox::Question, tr("Are you sure?"), tr("Are you sure you want to delete this shortcut?"),
                [this, row, fill] {
                    editor_core::saved_macros_remove(m_saved, static_cast<std::size_t>(row));
                    savedMacrosChanged();
                    fill(row);
                });
    });
    // A double click on a macro is Modify, as in the Shortcut Mapper.
    connect(list, &QTreeWidget::itemDoubleClicked, modify, [modify] { modify->click(); });
    connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
    connect(dialog, &QDialog::finished, this, [this] { m_editor->setFocus(); });

    auto *buttons = new QVBoxLayout;
    buttons->addWidget(modify);
    buttons->addWidget(remove);
    buttons->addStretch();
    buttons->addWidget(close);
    auto *layout = new QHBoxLayout(dialog);
    layout->addWidget(list, 1);
    layout->addLayout(buttons);

    dialog->open();
}
