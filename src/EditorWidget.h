#pragma once

#include <ScintillaEditBase.h>

// The Scintilla editing widget with the adjustments this app needs.
class EditorWidget : public ScintillaEditBase
{
    Q_OBJECT

public:
    explicit EditorWidget(QWidget *parent = nullptr);

protected:
    void keyPressEvent(QKeyEvent *event) override;
};
