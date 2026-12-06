#pragma once

#include <ScintillaEditBase.h>

// The Scintilla editing widget with the adjustments this app needs.
class EditorWidget : public ScintillaEditBase
{
    Q_OBJECT

public:
    explicit EditorWidget(QWidget *parent = nullptr);

    // Whether a key press or typed text is being handled right now: what the
    // editor does then is the user's doing, which matters to macro recording.
    bool handlingInput() const { return m_inputDepth > 0; }

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;

private:
    int m_inputDepth = 0;
};
