# RustPad++

A Notepad++-style text editor that runs in the browser as WebAssembly.

- **User interface:** Qt Widgets (Qt for WebAssembly), thin C++ layer in `src/`.
- **Editing engine:** Scintilla 5.6.9 with its own Qt widget, plus Lexilla 5.5.5
  (the versions shipped with Notepad++ 8.9.9). Fetched at configure time by
  `cmake/Scintilla.cmake`, pinned by SHA-256.
- **Logic:** Rust crate `rust/editor_core`, linked in as a static library and
  called from C++ through a [cxx](https://cxx.rs) bridge (`cmake/RustCore.cmake`).

## Status

A text editor with typing, keyboard navigation and selection, mouse selection,
undo/redo, clipboard, line numbers, resizing and high-DPI rendering, plus the
status bar, menu bar, toolbar, tabs, file handling and syntax highlighting
described below. No search or settings yet.

Status bar with Notepad++'s six panels: document type, length and line count,
caret line/column with position or selection size, line endings, encoding and
INS/OVR. The texts and counting rules live in the Rust core
(`rust/editor_core/src/status_bar.rs`). The document type is the document's
language and the encoding that of its file; the panels are display-only. The panels have Notepad++'s widths where there is
room. In a narrow window the document type panel gives way first, then the
unused room inside the other panels, so the texts stay whole as long as they
fit (`status_bar_panel_widths` in the Rust core).

Menu bar, toolbar and tabs laid out like Notepad++'s:

- The menu tree, shortcut texts, command ids and toolbar layout are imported
  from Notepad++'s sources by `tools/import_notepad_plus_plus.py` into
  `rust/editor_core/src/menu_data.rs` and `src/generated/CommandIds.h`; the
  toolbar and tab icons land in `resources/icons`. `commands.rs` applies what
  differs here (browser-safe shortcuts, entries about Notepad++ itself hidden).
- A command is greyed out until `MainWindow::registerCommands` gives it a
  handler. Working so far: File > New, Open, Reload from Disk, Save, Save As,
  Save a Copy As, Save All, Rename, Close, Close All and Close Multiple
  Documents; Edit > Undo, Redo, Cut, Copy, Paste, Delete, Select All, Insert,
  Copy to Clipboard, Indent, Convert Case to, Line Operations,
  Comment/Uncomment, EOL Conversion and Blank Operations; View >
  Zoom, Word wrap, Show All Characters, Show Indent Guide, Next/Previous Tab;
  the Language menu; Macro > Start Recording, Stop Recording, Playback, Save
  Current Recorded Macro, Run a Macro Multiple Times, the saved macros and
  Modify Shortcut/Delete Macro; the Window document list; ? > About. Where
  Notepad++ has ? > Debug Info, the menu shows the app's version (see
  [Publishing](#publishing)).
- Each tab is a Scintilla document shown in the one editor widget
  (`DocumentManager`); caret, selection, scroll position and undo history are
  kept per document. New documents are named "new N" with the lowest free
  number (`documents.rs`).
- A visit starts with a welcome text in "new 1": forty lines on what the app
  is, its thanks to Notepad++ and how to use it (`welcome.txt` in the Rust
  core; its tests keep the shortcuts and numbers it names true). The text is
  not an edit: the document is unmodified, Undo does not remove it, and the
  first opened file takes its place as it would an empty "new 1"
  (`DocumentManager::fillNewDocument`). `?welcome=0` in the address starts
  with an empty document instead; the end-to-end tests use that.

Edit commands (`EditCommands`, `text_ops.rs`):

- Convert Case to, the sorts and the other Line Operations follow Notepad++'s
  own code, quirks included: which text a command takes (the selection, the
  selected lines or the whole document), what counts as a word or a number,
  and that the empty last line of a document is sorted along with the rest.
  The text work is in the Rust core; `EditCommands` picks the text and puts
  the selection back.
- Sort Lines In Locale Order asks the browser (`Intl.Collator`), which knows
  the user's language; so do Insert > Date Time (short) and (long). Date Time
  (customized) uses Notepad++'s default format, `yyyy-MM-dd HH:mm:ss`, until
  there are settings to change it.
- Copy to Clipboard copies names. A browser tells a page the name of a file
  and never its folder, so "Full File path" is the name too, and Copy Current
  Dir. Path stays greyed out.
- Comment/Uncomment uses the comment symbols of the document's language,
  imported from Notepad++'s `langs.model.xml`; normal text has none, so the
  commands do nothing there. A language without a line comment (HTML, CSS)
  gets its start and end symbols around each line, and one without a block
  comment (Python) a line comment from Block Comment, as in Notepad++.
- EOL Conversion changes every line ending of the document and the one new
  lines get. The menu offers the two the document does not have.
- Blank Operations work on the whole document, or on the lines of the
  selection. The tab width is the editor's (4).

Macros (`MacroController`, `macros.rs`, `saved_macros.rs`):

- Scintilla records the editor actions: between Start and Stop Recording it
  reports every action that can be replayed (typed text, caret moves,
  deletions, line commands). Menu commands are recorded by their ids. Which
  actions and which commands a macro may hold comes from Notepad++
  (`macro_data.rs`, generated from its sources). Mouse clicks are not
  recorded, as in Notepad++.
- Only what the user does is recorded: key presses and typed text reaching
  the editor, and commands. What the app sends to the editor at other times,
  such as loading a file, is not.
- A command Notepad++ records goes into the macro as that command, and what
  it does in the editor is then not recorded a second time. Close, Save, Save
  All and Reload are left out although Notepad++ records them: they finish
  later here, after a file has been written or a question answered, and a
  macro's next step must not run before that.
- Undo and Redo while recording are part of the macro, also by key.
- A playback, however many runs, is one step for Undo in every document it
  touches. Run until the end of file follows Notepad++'s rule
  (`run_until_eof_again`): it stops when the caret no longer changes line or
  turns round.
- Text pasted while recording is kept in the macro and replayed as that text,
  because a page cannot read the clipboard later without the browser asking.
  A paste of something the macro itself copied stays a paste, so "copy this
  word, paste it there" pastes what each run copies.
- Ctrl+Shift+R starts and stops a recording, as in Notepad++, and Ctrl+Shift+P
  plays back; both are kept from the browser (reload, print).
- Save Current Recorded Macro gives the macro a name and, if wanted, a
  shortcut, and lists it at the end of the Macro menu. The shortcut is chosen
  with tick boxes and a list of keys, as in Notepad++ (`ShortcutDialog`). One
  that cannot work is refused with the reason: a key without Ctrl or Alt, a
  combination the browser keeps for its own tabs and windows (Ctrl+N, Ctrl+T,
  Ctrl+W and the like), or one a menu command or another macro has already.
- Saved macros are kept by the browser for the site (`localStorage`, under
  `rustpad.macros`), so they are there on the next visit in the same browser.
  They are stored as plain text, one line per macro and one per step
  (`saved_macros_to_text`). When read back, only steps a recording can
  produce are accepted, and a macro with anything else in it is left out:
  a step is a message to the editing component, and stored text can be
  changed from outside the app. Without storage (some private windows) saved
  macros last until the page is closed, and the app says so once.
- A first visit starts with the macro Notepad++ comes with, Trim Trailing
  Space and Save (Alt+Shift+S). Modify Shortcut/Delete Macro renames a macro,
  changes its shortcut or deletes it; Notepad++ opens its Shortcut Mapper
  there, of which this is the part for macros.
- Run a Macro Multiple Times offers the recorded macro and the saved ones.
- Not built yet: search steps in macros, which need Search.

Files (`FileController`, `WasmFiles`):

- In Chrome and Edge, files are opened and saved in place through the File
  System Access API; the browser asks for permission the first time a file is
  written. Other browsers get an upload field for Open and a download for
  Save.
- The editor always holds UTF-8. `files.rs` in the Rust core detects a file's
  encoding (UTF-8, UTF-8 with BOM, UTF-16 LE/BE with BOM, otherwise ANSI as
  Windows-1252) and its line endings when it is opened, and converts back when
  it is saved, so a file keeps the encoding and line endings it had.
- A new document, and a file without any line ending yet, gets the line
  endings of the system the browser runs on: Windows (CR LF) on Windows, Unix
  (LF) everywhere else (`default_eol_mode` in `documents.rs`).
- Closing a changed document asks "Save file?" (Yes/No/Cancel), one document
  at a time. The page also warns before it is closed or reloaded while
  anything is unsaved.
- Save All saves the changed documents that have a file. Documents that were
  never saved are left for Save As, because the browser only allows one file
  picker per click or key press; while only such documents have changes, Save
  All is greyed out.
- A file that is open in one tab is not written to from another: Save As and
  Save a Copy As onto it are refused with a message, as in Notepad++.
- Reading and writing take time in which the user can go on typing or start
  another command. A save counts only for the text that was written: what is
  typed meanwhile leaves the document unsaved (`DocumentManager::revision`).
  A reload that would replace text typed meanwhile asks first. File work is
  done one piece at a time (`state.serial` in `WasmFiles.cpp`), so opening a
  file that is just being saved under that name finds it open already.
- When some of several chosen files cannot be read, the others open and a
  message names the ones that failed.
- Every dialog is opened without blocking and continues in a callback: Qt for
  WebAssembly cannot wait inside a nested event loop.
- Chrome keeps Ctrl+N, Ctrl+W, Ctrl+Shift+W and Ctrl+Page up/down for itself,
  so New, Close, Close All and Next/Previous Tab use Ctrl+Alt+N, Ctrl+Alt+W,
  Ctrl+Alt+Shift+W and Ctrl+Alt+Page down/up. The other shortcuts are
  Notepad++'s (Ctrl+O, Ctrl+S, Ctrl+Alt+S, Ctrl+Shift+S, Ctrl+R) and stay with
  the app even while their command is greyed out, so Ctrl+S with nothing to
  save does not open the browser's own save dialog.
- Paste from the menu or toolbar reads the clipboard through the browser's
  asynchronous clipboard API, which may ask for permission once; Ctrl+V does
  not need it. If the browser refuses, a message says so and nothing is
  pasted.

Syntax highlighting (`Languages`, `languages.rs`):

- Lexilla, the lexer library Notepad++ uses, does the highlighting. Which
  lexer a language uses, its keywords, colours, file extensions and status bar
  wording are imported from Notepad++ (`ScintillaEditView`, `langs.model.xml`,
  `stylers.model.xml`) into `rust/editor_core/src/language_data.rs`.
- 91 languages of the Language menu work. Notepad++ sets most of them up with
  one `setLexer()` call, which `tools/import_notepad_plus_plus.py` reads from
  its source; the families it treats specially (C-like languages, JavaScript
  and TypeScript, HTML with PHP, ASP and JavaScript inside it, XML, JSON) are
  described by hand in that script (`SPECIAL_LANGUAGES`). Not offered:
  Objective-C (its lexer is Notepad++'s own), user-defined languages and
  MS-DOS Style.
- A language is chosen in the Language menu, or by the file: by its extension,
  by its name (`Makefile`, `CMakeLists.txt`) or, where those do not tell, by
  its first line (a `#!` line, `<?xml`, `<?php`, `<html`). As in Notepad++, a
  new file name decides anew unless the language was picked in the menu.
  Language > None (Normal Text) switches highlighting off. Each document has
  its own language.
- Text pasted into a new, empty document that is still normal text is looked
  at: the first-line rules apply, and SQL is recognised by its statements
  (`detect.rs`), which goes beyond Notepad++. It leaves prose and other
  programming languages alone, never overrides a language the user chose, and
  does not react to typing.
- Bold and italic are drawn as in Notepad++. Qt for WebAssembly brings only the
  regular face of the editor font and does not fake bold for fixed-width
  fonts, so the bold face is bundled (`resources/fonts`); italic is slanted by
  Qt.
- Not built yet: folding (the lexers already work out the fold levels), the
  per-language tab settings, and Notepad++'s substyles for user keywords.

Browser-specific behaviour worth knowing:

- Scintilla's built-in right-click menu and its drag-and-drop of selected text
  are switched off: both block in a nested event loop, which Qt for WebAssembly
  cannot run without Asyncify. Dropping text or files onto the editor is off
  as well until it is built properly.
- While the editor has focus, shortcuts it handles with Ctrl or Alt (for
  example Ctrl+D, Ctrl+L, Ctrl+U, Alt+Home) and Tab are kept from the browser;
  keys it does not handle still reach the browser. Ctrl+N, Ctrl+T and Ctrl+W
  always belong to the browser.
- Copy, cut and paste keys (Ctrl+C/X/V, Ctrl+Insert, Shift+Delete,
  Shift+Insert) are deliberately left to the browser as well, because the real
  clipboard content only arrives through the browser's own clipboard events.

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
tools\build-wasm.ps1 -Toolchain D:\prjs\wasm\toolchain               # build into build\wasm
tools\build-wasm.ps1 -Toolchain D:\prjs\wasm\toolchain -Serve        # build, then serve on port 8080
tools\build-wasm.ps1 -Toolchain D:\prjs\wasm\toolchain -NoTestHooks  # build for publishing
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

The tests read the app's state through `globalThis.editorTest`, which exists
only when the app is built with `EDITOR_TEST_HOOKS=ON`. The CMake option is off
by default; `tools\build-wasm.ps1` turns it on for development builds. Build
with `-NoTestHooks` for anything that is going to be published.

## Publishing

The app is published as static files to <https://rustpad.myrust.app>: Caddy on
the `contabogit` server serves `/opt/rustpad` (site block in
`deploy/Caddyfile.block`). There is no backend.

```powershell
tools\publish.ps1 -Toolchain D:\prjs\wasm\toolchain
```

Every published build has its own version number, which the app shows as
"Version x.y.z" in the ? menu and the About dialog, and the site as
<https://rustpad.myrust.app/version.txt>. It is the version of the Rust core in
`rust\editor_core\Cargo.toml`. `publish.ps1` raises its last number by one,
builds the app without the test hooks into `build\publish`, uploads it with
`deploy/deploy.sh` and then commits the new number as "Version x.y.z"; push
that commit afterwards. It publishes committed work only, and stops when
tracked files have uncommitted changes. `-KeepVersion` publishes under the
number the source has, for one that was set by hand (a new first or second
number).

The publishing build has its own folder, so the development build in
`build\wasm`, which has the test hooks, stays as it is. `deploy.sh` refuses a
build whose version is online already. It stores Brotli and gzip copies next
to the files and Caddy hands those out, which brings the 19 MB WebAssembly
file down to a download of about 5 MB.

The source is public at <https://github.com/viktorbk/rustpad> and is also kept
in the bare repository `contabogit:/srv/git/rustpad.git` (the remote `origin`).
Push to both after a commit:

```powershell
git push origin wasm
git push-github wasm       # a repo alias: pushes to the remote "github" with its deploy key
```

Pushing does not deploy anything: the app cannot be built on either server.

## Licensing

Qt for WebAssembly is available under GPL-3.0 or a commercial Qt license, so a
distributed build of this app must be GPL-3.0 unless a commercial license is
used. Scintilla and Lexilla have their own permissive license (see their
`License.txt`).
