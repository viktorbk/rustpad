#include "WasmBrowser.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>

#include <emscripten.h>

#include <cstdlib>

EM_JS_DEPS(editor_wasm_browser, "$UTF8ToString,$stringToUTF8,$lengthBytesUTF8,$stringToNewUTF8");

// The listener runs in the capture phase, so it sees the event before Qt does;
// cancelling the default does not stop the event from reaching Qt. The event
// is forgotten once its dispatch is over (the timer runs after it), so a later
// call can never act on an old key press. Tab with Ctrl, Alt or Meta is not
// the focus key and is left alone.
EM_JS(void, editor_track_key_events, (), {
    Module.editorKeyEvent = null;
    document.addEventListener('keydown', (event) => {
        Module.editorKeyEvent = event;
        setTimeout(() => {
            if (Module.editorKeyEvent === event) Module.editorKeyEvent = null;
        }, 0);
        if (event.key === 'Tab' && !event.ctrlKey && !event.altKey && !event.metaKey) event.preventDefault();
    }, true);
});

// Qt delivers the key event synchronously from the browser's keydown handler,
// so the remembered event is still being dispatched when this is called.
EM_JS(void, editor_cancel_browser_default_for_current_key, (), {
    if (Module.editorKeyEvent) Module.editorKeyEvent.preventDefault();
});

// Reports the UTF-8 byte length of the clipboard text, or -1 on refusal; the
// text itself is then fetched with editor_copy_clipboard_text.
EM_JS(void, editor_request_clipboard_text, (), {
    const done = (text) => {
        Module.editorClipboardText = text;
        _editor_clipboard_text_ready(text === null ? -1 : lengthBytesUTF8(text));
    };
    if (!navigator.clipboard || !navigator.clipboard.readText) {
        done(null);
        return;
    }
    navigator.clipboard.readText().then(done, () => done(null));
});

EM_JS(void, editor_copy_clipboard_text, (char *buffer, int size), {
    stringToUTF8(Module.editorClipboardText || "", buffer, size);
    Module.editorClipboardText = null;
});

EM_JS(void, editor_set_page_title, (const char *title), {
    document.title = UTF8ToString(title);
});

// The browser formats dates and times for the user's language and region the
// way Windows does for Notepad++. Newer browsers put a narrow no-break space
// before AM and PM; a plain space is what belongs in a text file.
EM_JS(char *, editor_local_date_time, (int longDate), {
    const now = new Date();
    const time = now.toLocaleTimeString(undefined, { hour: "numeric", minute: "2-digit" });
    const date = longDate ? now.toLocaleDateString(undefined, { dateStyle: "full" }) : now.toLocaleDateString();
    const plainSpaces = (text) => text.split(String.fromCharCode(0x202F)).join(" ").split(String.fromCharCode(0xA0)).join(" ");
    return stringToNewUTF8(plainSpaces(time + " " + date));
});

EM_JS(void, editor_local_now, (int *fields), {
    const now = new Date();
    HEAP32.set([now.getFullYear(), now.getMonth() + 1, now.getDate(), now.getHours(), now.getMinutes(), now.getSeconds()], fields >> 2);
});

// `keys` holds `count` keys separated by line feeds; `order` receives their
// indexes in sorted order.
EM_JS(void, editor_locale_sort_order, (const char *keys, int count, int descending, int *order), {
    const list = UTF8ToString(keys).split(String.fromCharCode(10));
    const collator = new Intl.Collator(undefined, { numeric: true, sensitivity: "accent" });
    const key = (index) => list[index] || "";
    const indexes = Array.from({ length: count }, (unused, index) => index);
    indexes.sort((a, b) => (descending ? collator.compare(key(b), key(a)) : collator.compare(key(a), key(b))));
    HEAP32.set(indexes, order >> 2);
});

// Chromium names the system in userAgentData ("Windows", "macOS", "Linux");
// the other browsers only have the older navigator.platform ("Win32",
// "MacIntel", "Linux x86_64"). The caller frees the returned string.
EM_JS(char *, editor_platform_name, (), {
    const name = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";
    return stringToNewUTF8(name);
});

// Returns 0 when the address has no such parameter; otherwise the caller frees
// the returned string.
EM_JS(char *, editor_url_parameter, (const char *name), {
    const value = new URLSearchParams(window.location.search).get(UTF8ToString(name));
    return value === null ? 0 : stringToNewUTF8(value);
});

// The browser's storage for this site. It can be switched off or full, and
// then throws; the app goes on without it. Returns 0 when nothing is stored
// under the key; otherwise the caller frees the returned string.
EM_JS(char *, editor_stored_text, (const char *key), {
    try {
        const text = window.localStorage.getItem(UTF8ToString(key));
        return text === null ? 0 : stringToNewUTF8(text);
    } catch (error) {
        return 0;
    }
});

EM_JS(int, editor_store_text, (const char *key, const char *text), {
    try {
        window.localStorage.setItem(UTF8ToString(key), UTF8ToString(text));
        return 1;
    } catch (error) {
        return 0;
    }
});

namespace {

std::function<void(const QString &)> g_clipboardCallback;

class MenuShortcutGuard : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Shortcut)
            editor_cancel_browser_default_for_current_key();
        return false;
    }
};

} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void editor_clipboard_text_ready(int byteLength)
{
    // The text is always taken over, so none is left behind in JavaScript.
    QString text;
    if (byteLength >= 0) {
        QByteArray buffer(byteLength + 1, '\0');
        editor_copy_clipboard_text(buffer.data(), static_cast<int>(buffer.size()));
        text = QString::fromUtf8(buffer.constData(), byteLength);
        if (text.isNull())
            text = QStringLiteral(""); // an empty clipboard is not a refusal
    }
    const auto callback = std::move(g_clipboardCallback);
    g_clipboardCallback = nullptr;
    if (callback)
        callback(text);
}

namespace wasm_browser {

void trackKeyEvents()
{
    editor_track_key_events();
}

void cancelBrowserDefaultForCurrentKey()
{
    editor_cancel_browser_default_for_current_key();
}

void keepMenuShortcutsFromBrowser(QCoreApplication *application)
{
    application->installEventFilter(new MenuShortcutGuard(application));
}

void readClipboardText(std::function<void(const QString &)> callback)
{
    // One request at a time: a second one while the browser is still
    // answering (it may be asking for permission) is dropped.
    if (g_clipboardCallback)
        return;
    g_clipboardCallback = std::move(callback);
    editor_request_clipboard_text();
}

void setPageTitle(const QString &title)
{
    editor_set_page_title(title.toUtf8().constData());
}

QString localDateTime(bool longDate)
{
    char *text = editor_local_date_time(longDate ? 1 : 0);
    const QString result = QString::fromUtf8(text);
    std::free(text);
    return result;
}

std::array<int, 6> localNow()
{
    std::array<int, 6> fields{};
    editor_local_now(fields.data());
    return fields;
}

QList<int> localeSortOrder(const QList<QByteArray> &keys, bool descending)
{
    QList<int> order(keys.size());
    if (!keys.isEmpty())
        editor_locale_sort_order(keys.join('\n').constData(), static_cast<int>(keys.size()), descending ? 1 : 0, order.data());
    return order;
}

QString platformName()
{
    char *name = editor_platform_name();
    const QString result = QString::fromUtf8(name);
    std::free(name);
    return result;
}

QString urlParameter(const QString &name)
{
    char *value = editor_url_parameter(name.toUtf8().constData());
    if (!value)
        return QString();
    QString result = QString::fromUtf8(value);
    std::free(value);
    if (result.isNull())
        result = QStringLiteral(""); // present and empty is not the same as absent
    return result;
}

QString storedText(const QString &key)
{
    char *text = editor_stored_text(key.toUtf8().constData());
    if (!text)
        return QString();
    QString result = QString::fromUtf8(text);
    std::free(text);
    if (result.isNull())
        result = QStringLiteral(""); // stored and empty is not the same as never stored
    return result;
}

bool storeText(const QString &key, const QString &text)
{
    return editor_store_text(key.toUtf8().constData(), text.toUtf8().constData()) != 0;
}

} // namespace wasm_browser
