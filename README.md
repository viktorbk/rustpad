# Editor (working title)

A Notepad++-style text editor that runs in the browser as WebAssembly.

- **User interface:** Qt Widgets (Qt for WebAssembly), thin C++ layer in `src/`.
- **Editing engine:** Scintilla 5.6.9 with its own Qt widget, plus Lexilla 5.5.5
  (the versions shipped with Notepad++ 8.9.9). Fetched at configure time by
  `cmake/Scintilla.cmake`, pinned by SHA-256.
- **Logic:** Rust crate `rust/editor_core`, linked in as a static library and
  called from C++ through a [cxx](https://cxx.rs) bridge (`cmake/RustCore.cmake`).

## Status

A small text editor: one editor filling the window, with typing, keyboard
navigation and selection, mouse selection, undo/redo, clipboard, line numbers,
resizing and high-DPI rendering. No files, tabs, menus or syntax highlighting
yet.

Status bar with Notepad++'s six panels: document type, length and line count,
caret line/column with position or selection size, line endings, encoding and
INS/OVR. The texts and counting rules live in the Rust core
(`rust/editor_core/src/status_bar.rs`). Document type and encoding are fixed
("Normal text file", "UTF-8") until languages and encodings exist, and the
panels are display-only.

Browser-specific behaviour worth knowing:

- Scintilla's built-in right-click menu and its drag-and-drop of selected text
  are switched off: both block in a nested event loop, which Qt for WebAssembly
  cannot run without Asyncify.
- While the editor has focus, shortcuts it handles (for example Ctrl+D, Ctrl+L,
  Ctrl+U, Tab) are kept from the browser; keys it does not handle still reach
  the browser. Ctrl+N, Ctrl+T and Ctrl+W always belong to the browser.

## Toolchain (one-time setup, Windows)

Everything lives in one folder outside the repo, referred to as `<toolchain>`.

| Tool | Version | Notes |
|---|---|---|
| Emscripten | 5.0.5 | the version Qt 6.12 is built with; must match exactly |
| Qt for WebAssembly | 6.12.1 `wasm_singlethread` | modules: qtbase, qt5compat |
| Qt host tools | 6.12.1 `msvc2022_64` | qtbase only (moc, rcc, uic) |
| Rust target | `wasm32-unknown-emscripten` | |
| CMake, Ninja | from PyPI | installed into `<toolchain>\venv` |

```powershell
$tc = "D:\prjs\wasm\toolchain"   # any folder without spaces

git clone --depth 1 https://github.com/emscripten-core/emsdk.git "$tc\emsdk"
& "$tc\emsdk\emsdk.bat" install 5.0.5
& "$tc\emsdk\emsdk.bat" activate 5.0.5

python -m venv "$tc\venv"
& "$tc\venv\Scripts\python.exe" -m pip install py7zr cmake ninja

$py = "$tc\venv\Scripts\python.exe"; $qt = "$tc\qt\6.12.1"
& $py tools\fetch_qt.py --repo all_os/wasm/qt6_6121/qt6_6121_wasm_singlethread `
    --package "^qt\.qt6\.6121\.(addons\.qt5compat\.)?wasm_singlethread$" `
    --archive "^(qtbase|qt5compat)-" --out "$qt\wasm_singlethread" --cache "$tc\qt\_downloads"
& $py tools\fetch_qt.py --repo windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64 `
    --package "^qt\.qt6\.6121\.win64_msvc2022_64$" `
    --archive "^qtbase-" --out "$qt\msvc2022_64" --cache "$tc\qt\_downloads"

rustup target add wasm32-unknown-emscripten
```

`tools/fetch_qt.py` downloads the open-source Qt packages from Qt's public
download server and checks each against its published SHA-256.

## Build and run

```powershell
tools\build-wasm.ps1 -Toolchain D:\prjs\wasm\toolchain          # build into build\wasm
tools\build-wasm.ps1 -Toolchain D:\prjs\wasm\toolchain -Serve   # build, then serve on port 8080
```

Then open <http://localhost:8080/editor.html>. Setting the `WASM_TOOLCHAIN`
environment variable makes `-Toolchain` unnecessary.

## Tests

```powershell
node tests\e2e\run.mjs          # end-to-end tests against build\wasm
cargo test                      # Rust unit tests, run natively in rust\editor_core
```

The end-to-end tests start their own local server, open the built app in
headless Chrome and drive it with real keyboard and mouse input over the
DevTools Protocol. They need Node 22 or later and an installed Chrome, and no
npm packages. Headless Chrome keeps its own clipboard, so the copy and paste
tests do not touch the system clipboard. Screenshots go to `tests\e2e\out`.

The tests read the editor's state through `globalThis.editorTest`, which the
app exposes when built with `EDITOR_TEST_HOOKS=ON` (the default; turn it off
for a release build).

## Licensing

Qt for WebAssembly is available under GPL-3.0 or a commercial Qt license, so a
distributed build of this app must be GPL-3.0 unless a commercial license is
used. Scintilla and Lexilla have their own permissive license (see their
`License.txt`).
