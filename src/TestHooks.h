#pragma once

class EditorStatusBar;
class ScintillaEditBase;

namespace test_hooks {

// Publishes `globalThis.editorTest` in the page so the end-to-end tests can
// read the app's state: `text()`, `send(message, wParam, lParam)` and
// `statusBar()` (the panel texts, left to right).
void install(ScintillaEditBase *editor, EditorStatusBar *statusBar);

} // namespace test_hooks
