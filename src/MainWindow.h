#pragma once

#include <QByteArray>
#include <QList>
#include <QMainWindow>

class Commands;
class DocumentManager;
class DocumentTabBar;
class EditCommands;
class EditorStatusBar;
class EditorWidget;
class FileController;
class MacroController;
class QMenu;
class QToolBar;
class QToolButton;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildMenuBarButtons();
    void registerCommands();
    void configureEditor();
    void configureDocument();
    void applyStyles(int language);
    void detectLanguageOfInsertedText(qsizetype length, const QByteArray &text);
    int lineNumberDigits() const;
    void updateLineNumberMargin();

    // Brings status bar, command states, tab icon and title in line with the editor.
    void refreshUi();
    void refreshStatusBar();
    void refreshCommandStates();
    void refreshTitle();

    void fillDocumentList(QMenu *menu, bool numbered);
    void paste();
    void showAbout();
    void showNotice(const QString &title, const QString &text);

    EditorWidget *m_editor = nullptr;
    EditorStatusBar *m_statusBar = nullptr;
    Commands *m_commands = nullptr;
    QToolBar *m_toolBar = nullptr;
    DocumentTabBar *m_tabBar = nullptr;
    DocumentManager *m_documents = nullptr;
    FileController *m_files = nullptr;
    EditCommands *m_editCommands = nullptr;
    MacroController *m_macros = nullptr;
    QToolButton *m_newButton = nullptr;
    QToolButton *m_listButton = nullptr;
    QToolButton *m_closeButton = nullptr;
    int m_lineNumberDigits = 0;
    // The Language menu commands that work, and the language whose colours
    // the editor has at the moment.
    QList<int> m_languageCommands;
    int m_styledLanguage = 0;
    // What the Encoding and Language menus have ticked; -1 before the first time.
    int m_tickedEncoding = -1;
    int m_tickedLanguage = -1;
    bool m_unsavedWarning = false;
};
