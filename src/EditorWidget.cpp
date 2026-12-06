#include "EditorWidget.h"

#ifdef Q_OS_WASM
#include "WasmBrowser.h"
#endif

#include <QKeyEvent>

namespace {

#ifdef Q_OS_WASM
// True for an editor shortcut whose browser counterpart must not run as well:
// a key with Ctrl or with Alt that the editor has a command for, such as
// Ctrl+D (browser: bookmark) or Alt+Home (browser: home page).
//
// Left to the browser are:
//   - keys without Ctrl and Alt: typing and navigation, which the browser's
//     hidden input element has to see as well;
//   - Ctrl+Alt, which is AltGr and types characters;
//   - Ctrl+C, Ctrl+X, Ctrl+V and Ctrl+Insert, because Qt completes copy, cut
//     and paste through the browser's own clipboard events. (Shift+Insert and
//     Shift+Delete, the other clipboard keys, have neither Ctrl nor Alt.)
bool isShortcutToKeepFromBrowser(const QKeyEvent &event)
{
    const Qt::KeyboardModifiers modifiers = event.modifiers();
    const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
    const bool alt = modifiers.testFlag(Qt::AltModifier);
    if (ctrl == alt)
        return false;

    if (ctrl && !modifiers.testFlag(Qt::ShiftModifier)) {
        switch (event.key()) {
        case Qt::Key_C:
        case Qt::Key_X:
        case Qt::Key_V:
        case Qt::Key_Insert:
            return false;
        default:
            break;
        }
    }
    return true;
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
    ++m_inputDepth;
    ScintillaEditBase::keyPressEvent(event);
    --m_inputDepth;

#ifdef Q_OS_WASM
    if (event->isAccepted() && isShortcutToKeepFromBrowser(*event))
        wasm_browser::cancelBrowserDefaultForCurrentKey();
#endif
}

// Text from the browser's input handling: composed characters and, on touch
// keyboards, all typing.
void EditorWidget::inputMethodEvent(QInputMethodEvent *event)
{
    ++m_inputDepth;
    ScintillaEditBase::inputMethodEvent(event);
    --m_inputDepth;
}
