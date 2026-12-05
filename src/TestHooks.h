#pragma once

class ScintillaEditBase;

namespace test_hooks {

// Publishes `globalThis.editorTest` in the page so the end-to-end tests can
// read the editor's state: `text()` and `send(message, wParam, lParam)`.
void install(ScintillaEditBase *editor);

} // namespace test_hooks
