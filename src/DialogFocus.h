#pragma once

#include <QDialog>
#include <QEvent>
#include <QGuiApplication>
#include <QInputMethod>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

// Puts the keyboard focus where it belongs once a dialog is up. Qt for
// WebAssembly does not get this right by itself:
//   - in a question, the focus lands on the second button, so Enter would
//     pick "No" although "Yes" is the default;
//   - with a text field, typed text only arrives once the window's hidden
//     input element has the browser's keyboard focus, which asking for the
//     input panel arranges.
//
// Create one with the dialog as its parent before the dialog is opened:
//     new DialogFocus(dialog);
class DialogFocus : public QObject
{
public:
    explicit DialogFocus(QDialog *dialog)
        : QObject(dialog)
    {
        dialog->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::WindowActivate) {
            QTimer::singleShot(0, watched, [dialog = static_cast<QDialog *>(watched)] {
                // A number field holds a line edit too.
                if (auto *field = dialog->findChild<QLineEdit *>()) {
                    field->setFocus();
                    field->selectAll();
                    QGuiApplication::inputMethod()->show();
                } else if (auto *box = qobject_cast<QMessageBox *>(dialog); box && box->defaultButton()) {
                    box->defaultButton()->setFocus();
                }
            });
        }
        return false;
    }
};
