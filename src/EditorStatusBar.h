#pragma once

#include "editor_core/src/lib.rs.h"

#include <QList>
#include <QStatusBar>

#include <array>

class QLabel;

// Status bar laid out like Notepad++'s: document type, size, caret position
// and selection, line endings, encoding and typing mode.
class EditorStatusBar : public QStatusBar
{
    Q_OBJECT

public:
    struct PanelInfo {
        QString text;
        int width = 0;       // current width in pixels
        int neededWidth = 0; // width the text needs, padding included
    };

    explicit EditorStatusBar(QWidget *parent = nullptr);

    void showTexts(const editor_core::StatusBarTexts &texts);

    // Panel texts, left to right.
    QStringList texts() const;
    // The six text panels, left to right.
    QList<PanelInfo> panels() const;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void layoutPanels();

    QWidget *m_row = nullptr;
    QLabel *m_documentType = nullptr;
    QLabel *m_documentSize = nullptr;
    QLabel *m_position = nullptr;
    QLabel *m_eolFormat = nullptr;
    QLabel *m_encoding = nullptr;
    QLabel *m_typingMode = nullptr;
    QLabel *m_tail = nullptr;
    // What the current panel positions were computed from.
    bool m_laidOut = false;
    quint32 m_laidOutWidth = 0;
    std::array<quint32, 5> m_laidOutNeeded{};
};
