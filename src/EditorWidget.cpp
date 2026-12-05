#include "EditorWidget.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <QKeyEvent>

namespace {

#ifdef Q_OS_WASM
// True for an editor shortcut whose browser counterpart must not run as well.
// Ctrl+Alt is left alone because it is AltGr, which types characters. Copy,
// cut and paste are left alone because Qt completes them through the
// browser's own clipboard events.
bool isShortcutToKeepFromBrowser(const QKeyEvent &event)
{
    const Qt::KeyboardModifiers modifiers = event.modifiers();
    if (!modifiers.testFlag(Qt::ControlModifier) || modifiers.testFlag(Qt::AltModifier))
        return false;
    switch (event.key()) {
    case Qt::Key_C:
    case Qt::Key_X:
    case Qt::Key_V:
        return false;
    default:
        return true;
    }
}
#endif

} // namespace

EditorWidget::EditorWidget(QWidget *parent)
    : ScintillaEditBase(parent)
{
}

void EditorWidget::keyPressEvent(QKeyEvent *event)
{
    // Scintilla leaves the event accepted only if it has a command for the key.
    ScintillaEditBase::keyPressEvent(event);

#ifdef Q_OS_WASM
    if (event->isAccepted() && isShortcutToKeepFromBrowser(*event))
        wasm_browser::cancelBrowserDefaultForCurrentKey();
#endif
}
