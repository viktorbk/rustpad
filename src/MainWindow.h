#pragma once

#include <QMainWindow>

class ScintillaEditBase;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void configureEditor();

    ScintillaEditBase *m_editor = nullptr;
};
