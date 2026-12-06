#pragma once

#include "ShortcutDialog.h"
#include "editor_core/src/lib.rs.h"

#include <Scintilla.h>
#include <ScintillaMessages.h>
#include <ScintillaTypes.h>

#include <QList>
#include <QObject>

class Commands;
class DocumentManager;
class EditorWidget;
class QAction;
class QWidget;

// The Macro menu: recording what the user does in the editor and playing it
// back, once or many times.
//
// Scintilla does the recording of editor actions: between SCI_STARTRECORD and
// SCI_STOPRECORD it reports every action that can be replayed as a message.
// Menu commands are recorded by their ids. What goes into a macro is decided
// by the Rust core, following Notepad++.
//
// Only what the user does is recorded: key presses and typed text reaching
// the editor, and commands. What the app itself sends to the editor at other
// times (loading a file, showing another tab) is not.
//
// A recorded macro can be saved under a name, with a shortcut. Saved macros
// are listed in the Macro menu and kept in the browser between visits.
class MacroController : public QObject
{
    Q_OBJECT

public:
    MacroController(EditorWidget *editor, DocumentManager *documents, Commands *commands, QWidget *window,
                    QObject *parent = nullptr);

    // Brackets something done to the editor on the user's behalf outside a key
    // press or a command, such as the paste that follows once the browser has
    // handed over the clipboard.
    void beginUserAction();
    void endUserAction();

private:
    void registerCommands();
    void refreshStates();

    void toggleRecording();
    void startRecording();
    void stopRecording();
    bool recordsEditorActions() const;
    void recordMessage(Scintilla::Message message, Scintilla::uptr_t wParam, Scintilla::sptr_t lParam);
    void commandStarting(int id);
    void commandFinished(int id);

    // Plays `steps` `times` times, or until the end of the file if `times`
    // is negative, as one step for Undo.
    void run(int times, const rust::Vec<editor_core::MacroStep> &steps);
    void playOnce(const rust::Vec<editor_core::MacroStep> &steps, QList<int> &documentsInUndoAction);
    void play(const editor_core::MacroStep &step);
    void askHowOften();

    void loadSavedMacros();
    // Stores the saved macros and brings the menu in line with them.
    void savedMacrosChanged();
    void rebuildMenu();
    void saveCurrentMacro();
    void manageSavedMacros();
    // What is wrong with a name and shortcut for a saved macro, in words;
    // `ownIndex` is the macro they are for, or -1 for a new one.
    QString shortcutProblem(const ShortcutDialog::Choice &choice, int ownIndex) const;

    EditorWidget *m_editor;
    DocumentManager *m_documents;
    Commands *m_commands;
    QWidget *m_window;

    rust::Vec<editor_core::MacroStep> m_steps;
    bool m_recording = false;
    bool m_playing = false;
    // Commands being run, innermost last: whether each was recorded as a
    // command. While one that was is running, what it sends to the editor is
    // not recorded a second time.
    QList<bool> m_runningCommands;
    int m_userActions = 0;

    // What the "Run a Macro Multiple Times" dialog was last set to.
    int m_times = 1;
    bool m_untilEndOfFile = false;

    rust::Vec<editor_core::SavedMacro> m_saved;
    // The recorded macro has been saved; Notepad++ offers that once.
    bool m_recordedIsSaved = false;
    // The user has been told that the browser keeps nothing.
    bool m_storageWarned = false;
    // What this class has added to the Macro menu.
    QList<QAction *> m_menuEntries;
};
