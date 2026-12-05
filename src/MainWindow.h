#pragma once

#include <QMainWindow>

class EditorStatusBar;
class EditorWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void configureEditor();
    void refreshStatusBar();

    EditorWidget *m_editor = nullptr;
    EditorStatusBar *m_statusBar = nullptr;
};
