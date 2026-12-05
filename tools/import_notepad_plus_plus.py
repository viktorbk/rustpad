"""Import the menu structure, command ids, shortcuts and icons from Notepad++.

Reads Notepad++'s own sources at a pinned release tag and writes:

  rust/editor_core/src/menu_data.rs   menu tree, shortcuts and toolbar layout
  src/generated/CommandIds.h          the command ids used by menu and toolbar
  resources/icons/toolbar/*.bmp       standard toolbar icons
  resources/icons/tabbar/*.ico        tab bar icons
  resources/icons.qrc                 Qt resource list for the icons

The downloaded sources are cached under build/notepad-plus-plus/<tag>/ and are
not part of this repository; the generated files and the icons are. All of it
derives from Notepad++, which is licensed GPL-3.0-or-later.

Usage:  python tools/import_notepad_plus_plus.py [--tag v8.9.9.1]
"""

from __future__ import annotations

import argparse
import re
import sys
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
RAW_BASE = "https://raw.githubusercontent.com/notepad-plus-plus/notepad-plus-plus"
SOURCE_DIR = "PowerEditor/src"
SOURCE_FILES = [
    "Notepad_plus.rc",
    "Notepad_plus.cpp",
    "Parameters.cpp",
    "menuCmdID.h",
    "resource.h",
    "WinControls/WindowsDlg/WindowsDlgRc.h",
]
TAB_BAR_ICONS = [
    "saved.ico",
    "unsaved.ico",
    "readonly.ico",
    "closeTabButton.ico",
    "closeTabButton_hoverIn.ico",
    "closeTabButton_hoverOnTab.ico",
    "closeTabButton_push.ico",
]

# Key names as Notepad++ shows them in its menus.
KEY_NAMES = {
    "VK_BACK": "Backspace", "VK_TAB": "Tab", "VK_RETURN": "Enter", "VK_ESCAPE": "Esc",
    "VK_SPACE": "Spacebar", "VK_PRIOR": "Page up", "VK_NEXT": "Page down", "VK_END": "End",
    "VK_HOME": "Home", "VK_LEFT": "Left", "VK_UP": "Up", "VK_RIGHT": "Right", "VK_DOWN": "Down",
    "VK_INSERT": "INS", "VK_DELETE": "DEL", "VK_MULTIPLY": "Num *", "VK_ADD": "Num +",
    "VK_SUBTRACT": "Num -", "VK_DECIMAL": "Num .", "VK_DIVIDE": "Num /",
}
KEY_NAMES.update({f"VK_{c}": c for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"})
KEY_NAMES.update({f"VK_F{n}": f"F{n}" for n in range(1, 25)})
KEY_NAMES.update({f"VK_NUMPAD{n}": f"Numpad {n}" for n in range(10)})


def fetch(tag: str, relative: str, cache: Path) -> Path:
    target = cache / relative
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        url = f"{RAW_BASE}/{tag}/{SOURCE_DIR}/{relative}"
        with urllib.request.urlopen(urllib.request.Request(url), timeout=120) as response:
            target.write_bytes(response.read())
    return target


def read_text(path: Path) -> str:
    data = path.read_bytes()
    for encoding in ("utf-8-sig", "utf-16", "cp1252"):
        try:
            return data.decode(encoding).replace("\r\n", "\n")
        except UnicodeDecodeError:
            continue
    raise SystemExit(f"cannot decode {path}")


def parse_defines(texts: list[str]) -> dict[str, int]:
    """Resolves `#define NAME (OTHER + 3)` style constants to numbers."""
    raw: dict[str, str] = {}
    for text in texts:
        for match in re.finditer(r"^[ \t]*#define[ \t]+(\w+)[ \t]+([^\r\n/]+?)[ \t]*(?://.*)?$", text, re.MULTILINE):
            raw.setdefault(match.group(1), match.group(2))

    resolved: dict[str, int] = {}

    def resolve(name: str, trail: tuple[str, ...] = ()) -> int | None:
        if name in resolved:
            return resolved[name]
        if name not in raw or name in trail:
            return None
        expression = raw[name]
        for token in set(re.findall(r"[A-Za-z_]\w*", expression)):
            value = resolve(token, trail + (name,))
            if value is None:
                return None
            expression = re.sub(rf"\b{token}\b", str(value), expression)
        if not re.fullmatch(r"[0-9xXa-fA-F+\-() \t]+", expression):
            return None
        resolved[name] = int(eval(expression, {"__builtins__": {}}))  # digits, +, - and brackets only
        return resolved[name]

    for name in raw:
        resolve(name)
    return resolved


def parse_menu(rc: str) -> list[dict]:
    """Flattens the main menu resource into rows with a nesting depth."""
    lines = rc.splitlines()
    start = next(index for index, line in enumerate(lines) if re.match(r"^IDR_M30_MENU\s+MENU", line))
    rows: list[dict] = []
    depth = -1
    for line in lines[start + 1:]:
        stripped = line.strip()
        if stripped == "BEGIN":
            depth += 1
        elif stripped == "END":
            depth -= 1
            if depth < 0:
                break
        elif stripped.startswith("POPUP"):
            label = re.match(r'POPUP\s+"((?:[^"]|"")*)"', stripped).group(1).replace('""', '"')
            rows.append({"depth": depth, "kind": "Submenu", "name": "", "label": label})
        elif stripped.startswith("MENUITEM SEPARATOR"):
            rows.append({"depth": depth, "kind": "Separator", "name": "", "label": ""})
        elif stripped.startswith("MENUITEM"):
            match = re.match(r'MENUITEM\s+"((?:[^"]|"")*)"\s*,\s*(\w+)', stripped)
            rows.append({"depth": depth, "kind": "Command", "name": match.group(2),
                         "label": match.group(1).replace('""', '"')})
    return rows


def keep_compact_language_menu(rows: list[dict]) -> list[dict]:
    """The resource holds the Language menu twice (flat and grouped by letter);
    Notepad++ shows the grouped one by default, so the flat one is dropped.
    The three entries after "?" are the buttons at the right end of the menu bar."""
    result: list[dict] = []
    language_seen = False
    skipping = False
    for row in rows:
        if row["depth"] == 0:
            skipping = False
            if row["label"] == "&Language":
                skipping = not language_seen
                language_seen = True
            elif row["label"] in ("＋", "▼", "✕"):
                skipping = True
        if not skipping:
            result.append(row)
    return result


def shortcut_text(ctrl: str, alt: str, shift: str, key: str) -> str:
    if key not in KEY_NAMES:
        return ""
    parts = [name for flag, name in ((ctrl, "Ctrl"), (alt, "Alt"), (shift, "Shift")) if flag == "true"]
    return "+".join(parts + [KEY_NAMES[key]])


def parse_shortcuts(parameters: str) -> dict[str, tuple[str, bool]]:
    """Command name -> (shortcut text, handled by the editing component)."""
    shortcuts: dict[str, tuple[str, bool]] = {}
    menu_key = re.compile(r"^\s*\{\s*(VK_\w+)\s*,\s*(IDM_\w+)\s*,\s*(true|false)\s*,\s*(true|false)\s*,\s*(true|false)\s*,")
    editor_key = re.compile(r'^\s*\{\s*L"[^"]*"\s*,\s*\w+\s*,\s*(true|false)\s*,\s*(true|false)\s*,\s*(true|false)\s*,\s*(VK_\w+|0)\s*,\s*(IDM_\w+)\s*\}')
    for line in parameters.splitlines():
        if match := menu_key.match(line):
            key, name, ctrl, alt, shift = match.groups()
            # A command can have several keys; Notepad++ shows the last one listed.
            if text := shortcut_text(ctrl, alt, shift, key):
                shortcuts[name] = (text, False)
        elif match := editor_key.match(line):
            ctrl, alt, shift, key, name = match.groups()
            if text := shortcut_text(ctrl, alt, shift, key):
                shortcuts.setdefault(name, (text, True))
    return shortcuts


def parse_toolbar(main_source: str, rc: str) -> list[tuple[str, str]]:
    """(command name, icon file name without extension); ("", "") is a separator."""
    block = main_source[main_source.index("static constexpr ToolBarButtonUnit toolBarIcons"):]
    block = block[:block.index("};")]
    bitmaps = dict(re.findall(r'^(IDR_\w+)\s+BITMAP\s+"icons/standard/toolbar/(\w+)\.bmp"', rc, re.MULTILINE))
    entries: list[tuple[str, str]] = []
    for line in block.splitlines():
        if line.strip().startswith("//"):
            continue
        if match := re.match(r"\s*\{\s*(\w+)\s*,.*,\s*(\w+)\s*\}", line):
            command, resource = match.groups()
            entries.append(("", "") if command == "0" else (command, bitmaps[resource]))
    return entries


def rust_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tag", default="v8.9.9.1", help="Notepad++ release tag to import from")
    args = parser.parse_args()

    cache = REPO_ROOT / "build" / "notepad-plus-plus" / args.tag
    sources = {relative: read_text(fetch(args.tag, relative, cache)) for relative in SOURCE_FILES}
    rc = sources["Notepad_plus.rc"]

    ids = parse_defines([sources["menuCmdID.h"], sources["resource.h"], sources["WinControls/WindowsDlg/WindowsDlgRc.h"]])
    shortcuts = parse_shortcuts(sources["Parameters.cpp"])
    menu = keep_compact_language_menu(parse_menu(rc))
    toolbar = parse_toolbar(sources["Notepad_plus.cpp"], rc)

    used = sorted({row["name"] for row in menu if row["kind"] == "Command"} | {name for name, _ in toolbar if name})
    missing = [name for name in used if name not in ids]
    if missing:
        raise SystemExit(f"command ids without a value: {', '.join(missing)}")

    header = f"// Generated by tools/import_notepad_plus_plus.py from Notepad++ {args.tag}\n" \
             "// (GPL-3.0-or-later). Do not edit by hand.\n"

    # --- Rust: menu tree and toolbar layout --------------------------------------
    out = [header, "use crate::commands::{MenuRow, RowKind, ToolbarRow};\n",
           "pub static MENU: &[MenuRow] = &["]
    for row in menu:
        text, editor_key = shortcuts.get(row["name"], ("", False))
        out.append(
            f"    MenuRow {{ depth: {row['depth']}, kind: RowKind::{row['kind']}, id: {ids.get(row['name'], 0)}, "
            f"label: {rust_string(row['label'])}, shortcut: {rust_string(text)}, "
            f"editor_key: {'true' if editor_key else 'false'} }},")
    out.append("];\n")
    out.append("/// Toolbar buttons left to right; id 0 is a separator.")
    out.append("pub static TOOLBAR: &[ToolbarRow] = &[")
    for name, icon in toolbar:
        out.append(f"    ToolbarRow {{ id: {ids[name] if name else 0}, icon: {rust_string(icon)} }},")
    out.append("];\n")
    out.append("/// Command ids, named and numbered as in Notepad++.")
    out.append("#[allow(dead_code)]")
    out.append("pub mod id {")
    out += [f"    pub const {name}: u32 = {ids[name]};" for name in used]
    out.append("}")
    (REPO_ROOT / "rust/editor_core/src/menu_data.rs").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")

    # --- C++: command ids -----------------------------------------------------------
    cpp = [header, "#pragma once\n", "// Command ids, named and numbered as in Notepad++.", "namespace cmd {\n"]
    cpp += [f"inline constexpr int {name} = {ids[name]};" for name in used]
    cpp.append("\n} // namespace cmd")
    generated = REPO_ROOT / "src/generated"
    generated.mkdir(parents=True, exist_ok=True)
    (generated / "CommandIds.h").write_text("\n".join(cpp) + "\n", encoding="utf-8", newline="\n")

    # --- icons ------------------------------------------------------------------------
    icons_root = REPO_ROOT / "resources" / "icons"
    icon_files: list[str] = []
    for folder, names in (("toolbar", sorted({f"{icon}.bmp" for _, icon in toolbar if icon})), ("tabbar", TAB_BAR_ICONS)):
        (icons_root / folder).mkdir(parents=True, exist_ok=True)
        for name in names:
            source = fetch(args.tag, f"icons/standard/{folder}/{name}", cache)
            (icons_root / folder / name).write_bytes(source.read_bytes())
            icon_files.append(f"icons/{folder}/{name}")
    qrc = ["<!-- " + header.replace("// ", "").strip().replace("\n", " ") + " -->", "<RCC>", '    <qresource prefix="/">']
    qrc += [f"        <file>{name}</file>" for name in icon_files]
    qrc += ["    </qresource>", "</RCC>"]
    (REPO_ROOT / "resources" / "icons.qrc").write_text("\n".join(qrc) + "\n", encoding="utf-8", newline="\n")

    commands = sum(1 for row in menu if row["kind"] == "Command")
    print(f"menu rows: {len(menu)} ({commands} commands), toolbar entries: {len(toolbar)}, "
          f"command ids: {len(used)}, icons: {len(icon_files)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
