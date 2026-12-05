#include "TestHooks.h"

#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <QByteArray>

#include <emscripten.h>

namespace {

ScintillaEditBase *g_editor = nullptr;
QByteArray g_textBuffer;

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE int editor_test_send(unsigned int message, unsigned int wParam, int lParam)
{
    return g_editor ? static_cast<int>(g_editor->send(message, wParam, lParam)) : 0;
}

// The returned pointer stays valid until the next call.
EMSCRIPTEN_KEEPALIVE const char *editor_test_text()
{
    if (!g_editor)
        return "";
    const sptr_t length = g_editor->send(SCI_GETLENGTH);
    g_textBuffer.resize(length + 1);
    g_editor->send(SCI_GETTEXT, static_cast<uptr_t>(length), reinterpret_cast<sptr_t>(g_textBuffer.data()));
    return g_textBuffer.constData();
}

} // extern "C"

EM_JS_DEPS(editor_test_hooks, "$UTF8ToString");

// EM_JS rather than EM_ASM: the latter splits its JavaScript at top-level commas.
EM_JS(void, editor_test_publish, (), {
    globalThis.editorTest = {
        send: (message, wParam = 0, lParam = 0) => _editor_test_send(message, wParam, lParam),
        text: () => UTF8ToString(_editor_test_text()),
    };
});

namespace test_hooks {

void install(ScintillaEditBase *editor)
{
    g_editor = editor;
    editor_test_publish();
}

} // namespace test_hooks
