#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <array>
#include <functional>

class QCoreApplication;

// Adjustments to how the hosting browser page treats the app.
//
// While a text widget has focus, Qt for WebAssembly handles key presses itself
// but never cancels the browser's own action for the key, because the browser
// has to keep feeding its hidden input element for input methods. That leaves
// two problems for an editor, which the functions below deal with:
//   - Tab also moves keyboard focus out of the app, after which key presses no
//     longer reach it reliably;
//   - editor shortcuts such as Ctrl+D or Ctrl+L also trigger the browser's
//     shortcut of the same name (bookmark dialog, address bar).
namespace wasm_browser {

// Starts remembering the key press being dispatched and keeps Tab from moving
// focus out of the app. Call once at startup.
void trackKeyEvents();

// Cancels the browser's own action for the key press currently being
// dispatched. Call while handling the matching Qt key event.
void cancelBrowserDefaultForCurrentKey();

// Cancels the browser's own action for every key press that triggers one of
// the app's menu shortcuts.
void keepMenuShortcutsFromBrowser(QCoreApplication *application);

// Reads the system clipboard as text through the browser's asynchronous
// clipboard API, which a key press is not needed for (the browser may ask the
// user for permission the first time). The callback gets a null string if the
// browser refuses. A call made while an earlier one is unanswered is ignored.
void readClipboardText(std::function<void(const QString &)> callback);

// Sets the title shown on the browser tab.
void setPageTitle(const QString &title);

// The time now with the date, as the user's system writes them: "5:42 AM
// 12/6/2026", or with the date in words when `longDate` is set. This is what
// Notepad++ gets from Windows for Edit > Insert > Date Time.
QString localDateTime(bool longDate);

// Year, month, day, hour, minute and second of the local time now.
std::array<int, 6> localNow();

// The order `keys` come in when sorted the way the user's language sorts
// text, ignoring case and reading digits as numbers: the indexes of the keys,
// first to last. Keys that sort alike keep their order.
QList<int> localeSortOrder(const QList<QByteArray> &keys, bool descending);

// Name of the system the browser runs on, as the browser reports it, for
// example "Windows", "Win32", "macOS" or "Linux x86_64". May be empty.
QString platformName();

// The value of a parameter in the page's address ("?name=value"), or a null
// string when the address does not have that parameter.
QString urlParameter(const QString &name);

// A text the browser keeps for this site between visits (its localStorage).
// `storedText` gives a null string when nothing was ever stored under the
// key, or when the browser gives the page no storage; `storeText` then
// returns false, and what was to be kept lasts until the page is closed.
QString storedText(const QString &key);
bool storeText(const QString &key, const QString &text);

} // namespace wasm_browser
