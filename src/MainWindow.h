#pragma once

#include <QMainWindow>

class Commands;
class DocumentManager;
class DocumentTabBar;
class EditorStatusBar;
class EditorWidget;
class QMenu;
class QToolBar;
class QToolButton;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void buildMenuBarButtons();
    void registerCommands();
    void configureEditor();
    void configureDocument();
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

    EditorWidget *m_editor = nullptr;
    EditorStatusBar *m_statusBar = nullptr;
    Commands *m_commands = nullptr;
    QToolBar *m_toolBar = nullptr;
    DocumentTabBar *m_tabBar = nullptr;
    DocumentManager *m_documents = nullptr;
    QToolButton *m_newButton = nullptr;
    QToolButton *m_listButton = nullptr;
    QToolButton *m_closeButton = nullptr;
    int m_lineNumberDigits = 0;
};
