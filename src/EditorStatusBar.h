#pragma once

#include "editor_core/src/lib.rs.h"

#include <QStatusBar>

class QLabel;

// Status bar laid out like Notepad++'s: document type, size, caret position
// and selection, line endings, encoding and typing mode.
class EditorStatusBar : public QStatusBar
{
    Q_OBJECT

public:
    explicit EditorStatusBar(QWidget *parent = nullptr);

    void showTexts(const editor_core::StatusBarTexts &texts);

    // Panel texts, left to right.
    QStringList texts() const;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QLabel *m_documentType = nullptr;
    QLabel *m_documentSize = nullptr;
    QLabel *m_position = nullptr;
    QLabel *m_eolFormat = nullptr;
    QLabel *m_encoding = nullptr;
    QLabel *m_typingMode = nullptr;
};
