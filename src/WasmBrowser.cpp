#include "WasmBrowser.h"

#include <emscripten.h>

// The listener runs in the capture phase, so it sees the event before Qt does;
// cancelling the default does not stop the event from reaching Qt.
EM_JS(void, editor_track_key_events, (), {
    Module.editorKeyEvent = null;
    document.addEventListener('keydown', (event) => {
        Module.editorKeyEvent = event;
        if (event.key === 'Tab') event.preventDefault();
    }, true);
});

// Qt delivers the key event synchronously from the browser's keydown handler,
// so the remembered event is still being dispatched when this is called.
EM_JS(void, editor_cancel_browser_default_for_current_key, (), {
    if (Module.editorKeyEvent) Module.editorKeyEvent.preventDefault();
});

namespace wasm_browser {

void trackKeyEvents()
{
    editor_track_key_events();
}

void cancelBrowserDefaultForCurrentKey()
{
    editor_cancel_browser_default_for_current_key();
}

} // namespace wasm_browser
