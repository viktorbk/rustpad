#include "MacroController.h"

#include "Commands.h"
#include "DialogFocus.h"
#include "DocumentManager.h"
#include "EditorWidget.h"
#include "generated/CommandIds.h"

#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QShortcut>
#include <QSpinBox>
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
    m_commands->setHandler(cmd::IDM_MACRO_PLAYBACKRECORDEDMACRO, [this] { run(1); });
    m_commands->setHandler(cmd::IDM_MACRO_RUNMULTIMACRODLG, [this] { askHowOften(); });
}

void MacroController::refreshStates()
{
    const editor_core::MacroCommandStates states = editor_core::macro_command_states(m_recording, !m_steps.empty());
    m_commands->setEnabled(cmd::IDM_MACRO_STARTRECORDINGMACRO, states.start);
    m_commands->setEnabled(cmd::IDM_MACRO_STOPRECORDINGMACRO, states.stop);
    m_commands->setEnabled(cmd::IDM_MACRO_PLAYBACKRECORDEDMACRO, states.playback);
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

void MacroController::run(int times)
{
    if (m_recording || m_playing || m_steps.empty())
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
        playOnce(documentsInUndoAction);
        const bool again = times >= 0 ? runs < times : editor_core::run_until_eof_again(untilEndOfFile, lineCount(), caretLine());
        if (!again)
            break;
    }
    for (int id : std::as_const(documentsInUndoAction))
        m_documents->endUndoAction(id);

    m_playing = false;
    m_editor->setFocus();
}

void MacroController::playOnce(QList<int> &documentsInUndoAction)
{
    for (const editor_core::MacroStep &step : m_steps) {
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
    auto *macroChoice = new QComboBox(macroBox);
    macroChoice->addItem(tr("Current recorded macro"));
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
    connect(dialog, &QDialog::finished, this, [this, times, untilEnd](int result) {
        m_editor->setFocus();
        if (result != QDialog::Accepted)
            return;
        m_times = times->value();
        m_untilEndOfFile = untilEnd->isChecked();
        run(m_untilEndOfFile ? -1 : m_times);
    });
    dialog->open();
}
