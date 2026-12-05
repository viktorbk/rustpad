#pragma once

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

} // namespace wasm_browser
