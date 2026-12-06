#pragma once

#include <QDialog>
#include <QString>

#include <cstdint>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Notepad++'s "Shortcut" dialog: a name, and a key combination chosen with
// three tick boxes and a list of keys. Choosing instead of pressing the keys
// suits a browser, where some combinations never reach the page.
//
// Open it with open() and read choice() when it finishes accepted.
class ShortcutDialog : public QDialog
{
    Q_OBJECT

public:
    struct Choice {
        QString name;
        bool ctrl = false;
        bool alt = false;
        bool shift = false;
        // Windows key code as Notepad++ keeps it; 0 for no shortcut.
        std::uint32_t key = 0;
    };

    // `problemWith` says in words what is wrong with a choice, or nothing if
    // it can be taken. OK is only offered for a choice without a problem.
    ShortcutDialog(const Choice &initial, std::function<QString(const Choice &)> problemWith, QWidget *parent = nullptr);

    Choice choice() const;

private:
    void refresh();

    QLineEdit *m_name;
    QCheckBox *m_ctrl;
    QCheckBox *m_alt;
    QCheckBox *m_shift;
    QComboBox *m_key;
    QLabel *m_problem;
    QPushButton *m_ok;
    std::function<QString(const Choice &)> m_problemWith;
};
