#include "TestHooks.h"

#include "EditorStatusBar.h"

#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <QByteArray>

#include <emscripten.h>

namespace {

ScintillaEditBase *g_editor = nullptr;
EditorStatusBar *g_statusBar = nullptr;
QByteArray g_textBuffer;

} // namespace

// The returned pointers stay valid until the next call of either text function.
extern "C" {

EMSCRIPTEN_KEEPALIVE int editor_test_send(unsigned int message, unsigned int wParam, int lParam)
{
    return g_editor ? static_cast<int>(g_editor->send(message, wParam, lParam)) : 0;
}

EMSCRIPTEN_KEEPALIVE const char *editor_test_text()
{
    if (!g_editor)
        return "";
    const sptr_t length = g_editor->send(SCI_GETLENGTH);
    g_textBuffer.resize(length + 1);
    g_editor->send(SCI_GETTEXT, static_cast<uptr_t>(length), reinterpret_cast<sptr_t>(g_textBuffer.data()));
    return g_textBuffer.constData();
}

// Panel texts separated by line feeds.
EMSCRIPTEN_KEEPALIVE const char *editor_test_status_bar()
{
    if (!g_statusBar)
        return "";
    g_textBuffer = g_statusBar->texts().join(QLatin1Char('\n')).toUtf8();
    return g_textBuffer.constData();
}

} // extern "C"

EM_JS_DEPS(editor_test_hooks, "$UTF8ToString");

// EM_JS rather than EM_ASM: the latter splits its JavaScript at top-level commas.
EM_JS(void, editor_test_publish, (), {
    globalThis.editorTest = {
        send: (message, wParam = 0, lParam = 0) => _editor_test_send(message, wParam, lParam),
        text: () => UTF8ToString(_editor_test_text()),
        statusBar: () => UTF8ToString(_editor_test_status_bar()).split(String.fromCharCode(10)),
    };
});

namespace test_hooks {

void install(ScintillaEditBase *editor, EditorStatusBar *statusBar)
{
    g_editor = editor;
    g_statusBar = statusBar;
    editor_test_publish();
}

} // namespace test_hooks
