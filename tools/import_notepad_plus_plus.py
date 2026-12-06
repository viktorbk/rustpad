"""Import the menu structure, command ids, shortcuts, icons and language
definitions from Notepad++.

Reads Notepad++'s own sources at a pinned release tag and writes:

  rust/editor_core/src/menu_data.rs   menu tree, shortcuts and toolbar layout
  rust/editor_core/src/language_data.rs
                                      lexer, keywords, colours and file
                                      extensions of the Language menu's languages
  rust/editor_core/src/macro_data.rs  what a macro may hold: editor messages
                                      and menu commands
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
import xml.etree.ElementTree as ElementTree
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
    "ScintillaComponent/ScintillaEditView.cpp",
    "ScintillaComponent/ScintillaEditView.h",
    "NppCommands.cpp",
    "WinControls/shortcut/shortcut.cpp",
]
# Editor messages that macros.rs in the Rust core refers to by name.
MACRO_MESSAGE_NAMES = [
    "SCI_NEWLINE", "SCI_REPLACESEL", "SCI_PASTE", "SCI_COPY", "SCI_CUT", "SCI_LINECOPY", "SCI_LINECUT",
    "SCI_COPYALLOWLINE", "SCI_CUTALLOWLINE", "SCI_LINEINDENT", "SCI_LINEDEDENT", "SCI_LINEREVERSE",
]
# Keyword lists are filed in langs.model.xml under these names; setLexer(L_X,
# LIST_0 | LIST_4) hands the lexer's lists 0 and 4 the words of the first and
# the fifth.
KEYWORD_CLASSES = ["instre1", "instre2", "type1", "type2", "type3", "type4", "type5", "type6", "type7"]

# Notepad++ sets most languages up in a small inline function that makes one
# setLexer() call; those are read from its source (generic_language below).
# The languages here get more than that (ScintillaEditView::setCppLexer,
# setXmlLexer, setJsLexer, ...) and are described by hand: whose lexer, whose
# styles, and for each of the lexer's keyword lists whose words (language,
# name in langs.model.xml). Languages are named by Notepad++'s LangType.
FOLD = {"fold": "1", "fold.compact": "0"}
CPP_PROPERTIES = {**FOLD, "fold.comment": "1", "fold.cpp.comment.explicit": "0", "fold.preprocessor": "1",
                  "lexer.cpp.track.preprocessor": "0"}
HTML_PROPERTIES = {**FOLD, "fold.html": "1", "fold.hypertext.comment": "1"}


def cpp_family(lang_type: str, extra: dict[str, str] | None = None) -> dict:
    lists = [(0, lang_type, "instre1"), (1, lang_type, "type1"), (3, lang_type, "instre2")]
    if lang_type != "L_RC":
        lists.append((2, "L_CPP", "type2"))  # Doxygen keywords
    return {"lexer": "L_CPP", "styles": [lang_type], "lists": lists, "properties": {**CPP_PROPERTIES, **(extra or {})}}


def json_family(lang_type: str, extra: dict[str, str] | None = None) -> dict:
    return {"lexer": lang_type, "styles": ["L_JSON"], "lists": [(0, "L_JSON", "instre1"), (1, "L_JSON", "instre2")],
            "properties": {**FOLD, "lexer.json.escape.sequence": "1", **(extra or {})}}


def props_family(lang_type: str) -> dict:
    return {"lexer": lang_type, "styles": [lang_type], "lists": [], "properties": {**FOLD, "fold.comment": "1"},
            "eol_filled": ["SCE_PROPS_SECTION"]}


# HTML with JavaScript, PHP and ASP (VBScript) inside it.
HTML_FAMILY = {
    "lexer": "L_HTML", "styles": ["L_HTML", "L_JS_EMBEDDED", "L_PHP", "L_ASP"],
    "lists": [(0, "L_HTML", "instre1"), (5, "L_HTML", "instre2"), (1, "L_JS_EMBEDDED", "instre1"),
              (4, "L_PHP", "instre1"), (2, "L_VB", "instre1")],
    "properties": {**HTML_PROPERTIES, "asp.default.language": "2"},
    "eol_filled": ["SCE_HJ_DEFAULT", "SCE_HJ_COMMENT", "SCE_HJ_COMMENTDOC", "SCE_HJ_TEMPLATELITERAL",
                   "SCE_HJA_TEMPLATELITERAL", "SCE_HPHP_DEFAULT", "SCE_HPHP_COMMENT", "SCE_HBA_DEFAULT"],
}
SPECIAL_LANGUAGES = {
    **{lang_type: cpp_family(lang_type) for lang_type in ("L_C", "L_CPP", "L_JAVA", "L_RC", "L_CS", "L_FLASH", "L_SWIFT")},
    "L_GOLANG": cpp_family("L_GOLANG", {"lexer.cpp.backquoted.strings": "1"}),
    "L_JAVASCRIPT": {
        "lexer": "L_JAVASCRIPT", "styles": ["L_JAVASCRIPT"],
        "lists": [(0, "L_JAVASCRIPT", "instre1"), (1, "L_JAVASCRIPT", "type1"), (2, "L_CPP", "type2"),
                  (3, "L_JAVASCRIPT", "instre2")],
        "properties": {**CPP_PROPERTIES, "lexer.cpp.backquoted.strings": "2"},
    },
    "L_TYPESCRIPT": {
        "lexer": "L_TYPESCRIPT", "styles": ["L_TYPESCRIPT"],
        "lists": [(0, "L_TYPESCRIPT", "instre1"), (1, "L_TYPESCRIPT", "type1"), (2, "L_CPP", "type2")],
        "properties": {**CPP_PROPERTIES, "lexer.cpp.backquoted.strings": "1"},
    },
    "L_TCL": {
        "lexer": "L_TCL", "styles": ["L_TCL"],
        "lists": [(0, "L_TCL", "instre1"), (1, "L_TCL", "type1"), (2, "L_TCL", "instre2"), (3, "L_TCL", "type2"),
                  (4, "L_TCL", "type3"), (5, "L_TCL", "type4"), (6, "L_TCL", "type5"), (7, "L_TCL", "type6"),
                  (8, "L_TCL", "type7")],
        "properties": {},
    },
    "L_XML": {"lexer": "L_XML", "styles": ["L_XML"], "lists": [(5, "L_XML", "instre1")],
              "properties": {**HTML_PROPERTIES, "lexer.xml.allow.scripts": "0"}},
    **{lang_type: HTML_FAMILY for lang_type in ("L_HTML", "L_PHP", "L_ASP", "L_JSP")},
    "L_JSON": json_family("L_JSON"),
    "L_JSON5": json_family("L_JSON5", {"lexer.json.allow.comments": "1"}),
    "L_BASH": {"lexer": "L_BASH", "styles": ["L_BASH"], "lists": [(0, "L_BASH", "instre1")],
               "properties": {**FOLD, "fold.comment": "1"}},
    "L_INI": props_family("L_INI"),
    "L_PROPS": props_family("L_PROPS"),
}
# Lexer properties whose value follows a Notepad++ setting; these are the
# values of its default settings.
SETTING_DEPENDENT_PROPERTIES = {"L_SQL": {"sql.backslash.escapes": "0"}}
# In the Language menu but not offered here, and why.
UNSUPPORTED_LANGUAGES = {
    "L_TEXT": "normal text, which is no language",
    "L_OBJC": "its lexer is Notepad++'s own and not part of Lexilla",
    "L_USER": "user-defined languages are a feature of their own",
    "L_EXTERNAL": "plugin lexers",
    "L_ASCII": "MS-DOS style text needs a font and a code page of its own",
}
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


def fetch(tag: str, relative: str, cache: Path, root: str = SOURCE_DIR) -> Path:
    """Downloads a file of the Notepad++ repository once; `root` is the folder `relative` is in."""
    target = cache / relative
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        url = "/".join(part for part in (RAW_BASE, tag, root, relative) if part)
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


def parse_language_names(source: str) -> dict[str, dict]:
    """Rows of ScintillaEditView::_langNameInfoArray by LangType."""
    rows = re.findall(r'\{L"([^"]+)",\s*L"([^"]*)",\s*L"([^"]*)",\s*(L_\w+),\s*"([^"]*)"\}', source)
    return {lang_type: {"name": name, "description": description, "lexer": lexer}
            for name, _short, description, lang_type, lexer in rows}


def parse_menu_languages(main_source: str) -> dict[str, str]:
    """Language menu command -> LangType, from Notepad_plus::menuID2LangType."""
    body = main_source[main_source.index("LangType Notepad_plus::menuID2LangType"):]
    body = body[:body.index("\n}\n")]
    return dict(re.findall(r"case (IDM_LANG_\w+)\s*:\s*return (L_\w+);", body))


def parse_lexer_functions(header: str) -> dict[str, str]:
    """Bodies of the inline set...Lexer() functions by name."""
    functions = {}
    for match in re.finditer(r"^\tvoid (set\w+Lexer)\([^)]*\)\s*(?:const\s*)?\{", header, re.MULTILINE):
        at = match.end()
        depth = 1
        while depth:
            depth += (header[at] == "{") - (header[at] == "}")
            at += 1
        functions[match.group(1)] = header[match.end():at - 1]
    return functions


def parse_doc_type_switch(source: str) -> dict[str, str]:
    """LangType -> the function ScintillaEditView::defineDocType calls for it."""
    body = source[source.index("void ScintillaEditView::defineDocType"):]
    body = body[:body.index("//All the global styles should put here")]
    result: dict[str, str] = {}
    pending: list[str] = []
    for line in body.splitlines():
        if match := re.match(r"\s*case (L_\w+)\s*:", line):
            pending.append(match.group(1))
        if match := re.search(r"\b(set\w+Lexer)\(", line):
            result.update({lang_type: match.group(1) for lang_type in pending})
            pending = []
        elif "break" in line:
            pending = []
    return result


def generic_language(lang_type: str, body: str) -> dict | None:
    """A language whose function is a setLexer() call plus literal settings."""
    call = re.search(r"\bsetLexer\(\s*(L_\w+)\s*,\s*([^,)]*)", body)
    if not call or call.group(1) != lang_type:
        return None
    indexes = sorted({int(index) for index in re.findall(r"LIST_(\d)", call.group(2))})
    # setLexer() itself switches folding on.
    properties = {**FOLD, "fold.comment": "1"}
    literal = r'SCI_SETPROPERTY,\s*reinterpret_cast<WPARAM>\("([^"]+)"\),\s*reinterpret_cast<LPARAM>\("([^"]*)"\)'
    properties.update(dict(re.findall(literal, body)))
    for name in re.findall(r'SCI_SETPROPERTY,\s*reinterpret_cast<WPARAM>\("([^"]+)"\),\s*reinterpret_cast<LPARAM>\((?!")', body):
        properties[name] = SETTING_DEPENDENT_PROPERTIES[lang_type][name]
    word_chars = re.search(r'SCI_SETWORDCHARS,\s*0,\s*reinterpret_cast<LPARAM>\("([^"]+)"\)', body)
    return {"lexer": lang_type, "styles": [lang_type],
            "lists": [(index, lang_type, KEYWORD_CLASSES[index]) for index in indexes],
            "properties": properties, "word_chars": word_chars.group(1) if word_chars else "",
            "eol_filled": re.findall(r"SCI_STYLESETEOLFILLED,\s*(SCE_\w+),\s*true", body),
            # Escape sequences in logs are only shown with View > Show All
            # Characters on; hidden is how they are with Notepad++'s default settings.
            "hidden": re.findall(r"SCI_STYLESETVISIBLE,\s*static_cast<WPARAM>\((SCE_\w+)\)", body)}


def font_style(text: str) -> tuple[bool, bool, bool]:
    """Notepad++'s fontStyle attribute: 1 bold, 2 italic, 4 underline."""
    bits = int(text) if text else 0
    return bool(bits & 1), bool(bits & 2), bool(bits & 4)


def import_languages(tag: str, cache: Path, sources: dict[str, str], ids: dict[str, int], in_menu: set[str]) -> dict:
    langs = ElementTree.parse(fetch(tag, "langs.model.xml", cache)).getroot()
    stylers = ElementTree.parse(fetch(tag, "stylers.model.xml", cache)).getroot()
    lexer_ids = parse_defines([read_text(fetch(tag, "lexilla/include/SciLexer.h", cache, root=""))])
    names = parse_language_names(sources["ScintillaComponent/ScintillaEditView.cpp"])
    functions = parse_lexer_functions(sources["ScintillaComponent/ScintillaEditView.h"])
    switch = parse_doc_type_switch(sources["ScintillaComponent/ScintillaEditView.cpp"])
    definitions = {language.get("name"): language for language in langs.findall("./Languages/Language")}
    order = list(definitions)

    def words(lang_type: str, keyword_class: str) -> str:
        definition = definitions.get(names[lang_type]["name"])
        keywords = definition.find(f"Keywords[@name='{keyword_class}']") if definition is not None else None
        return " ".join((keywords.text or "").split()) if keywords is not None else ""

    languages, left_out = [], []
    for command, lang_type in parse_menu_languages(sources["Notepad_plus.cpp"]).items():
        if command not in in_menu or lang_type in UNSUPPORTED_LANGUAGES:
            left_out.append(command)
            continue
        setup = SPECIAL_LANGUAGES.get(lang_type) or generic_language(lang_type, functions.get(switch.get(lang_type, ""), ""))
        if setup is None:
            raise SystemExit(f"{lang_type}: Notepad++ does more than a setLexer() call for it; describe it in SPECIAL_LANGUAGES")
        name = names[lang_type]["name"]
        eol_filled = {lexer_ids[constant] for constant in setup.get("eol_filled", [])}
        hidden = {lexer_ids[constant] for constant in setup.get("hidden", [])}
        styles: dict[int, dict] = {}
        for style_type in setup["styles"]:
            styler = stylers.find(f"./LexerStyles/LexerType[@name='{names[style_type]['name']}']")
            if styler is None:
                raise SystemExit(f"{lang_type}: no styles for {names[style_type]['name']} in stylers.model.xml")
            for style in styler.findall("WordsStyle"):
                bold, italic, underline = font_style(style.get("fontStyle", ""))
                style_id = int(style.get("styleID"))
                styles[style_id] = {"name": style.get("name"), "id": style_id,
                                    "foreground": style.get("fgColor") or None, "background": style.get("bgColor") or None,
                                    "bold": bold, "italic": italic, "underline": underline,
                                    "eol_filled": style_id in eol_filled, "hidden": style_id in hidden}
        for style_id in sorted((eol_filled | hidden) - set(styles)):
            styles[style_id] = {"name": "(no colours of its own)", "id": style_id, "foreground": None, "background": None,
                                "bold": False, "italic": False, "underline": False,
                                "eol_filled": style_id in eol_filled, "hidden": style_id in hidden}
        keyword_lists = [(index, words(source, keyword_class)) for index, source, keyword_class in sorted(setup["lists"])]
        languages.append({
            "name": name, "command": ids[command], "lexer": names[setup["lexer"]]["lexer"],
            "description": names[lang_type]["description"],
            "extensions": (definitions[name].get("ext", "") if name in definitions else "").split(),
            # What Edit > Comment/Uncomment puts around text in this language.
            "comments": [(definitions[name].get(attribute) or "") if name in definitions else ""
                         for attribute in ("commentLine", "commentStart", "commentEnd")],
            "keyword_lists": [(index, text) for index, text in keyword_lists if text],
            "properties": sorted(setup["properties"].items()), "word_chars": setup.get("word_chars", ""),
            "styles": [styles[style_id] for style_id in sorted(styles)],
        })
    # In the order of langs.model.xml: where two languages claim an extension,
    # Notepad++ gives it to the one that comes first there.
    languages.sort(key=lambda language: order.index(language["name"]) if language["name"] in order else len(order))
    return {"normal_text": names["L_TEXT"]["description"], "languages": languages, "left_out": sorted(left_out)}


def rust_bool(value: bool) -> str:
    return "true" if value else "false"


def rust_colour(value: str | None) -> str:
    return f"Some(0x{value})" if value else "None"


def write_language_data(header: str, imported: dict) -> None:
    # Many keyword lists are shared (the HTML family's above all), so each
    # distinct list is written once.
    pool: dict[str, str] = {}
    for language in imported["languages"]:
        for _index, text in language["keyword_lists"]:
            pool.setdefault(text, f"WORDS_{len(pool)}")

    out = [header, "use crate::languages::{LanguageDef, StyleDef};\n",
           "/// What a document without a language is called.",
           f"pub const NORMAL_TEXT_DESCRIPTION: &str = {rust_string(imported['normal_text'])};\n"]
    out += [f"const {name}: &str = {rust_string(text)};" for text, name in pool.items()]
    out += ["", "/// In the order of Notepad++'s langs.model.xml. Colours are 0xRRGGBB, as in its",
            "/// stylers.model.xml; `None` leaves the default colour.",
            "pub static LANGUAGES: &[LanguageDef] = &["]
    for language in imported["languages"]:
        out.append("    LanguageDef {")
        out.append(f"        command: {language['command']},")
        out.append(f"        name: {rust_string(language['name'])},")
        out.append(f"        lexer: {rust_string(language['lexer'])},")
        out.append(f"        description: {rust_string(language['description'])},")
        out.append(f"        extensions: &[{', '.join(rust_string(extension) for extension in language['extensions'])}],")
        out.append("        keyword_lists: &[" + ", ".join(f"({index}, {pool[text]})" for index, text in language["keyword_lists"]) + "],")
        out.append("        properties: &[" + ", ".join(
            f"({rust_string(key)}, {rust_string(value)})" for key, value in language["properties"]) + "],")
        out.append(f"        word_chars: {rust_string(language['word_chars'])},")
        out.append("        comment_line: {}, comment_start: {}, comment_end: {},".format(*map(rust_string, language["comments"])))
        out.append("        styles: &[")
        for style in language["styles"]:
            out.append(f"            StyleDef {{ id: {style['id']}, foreground: {rust_colour(style['foreground'])}, "
                       f"background: {rust_colour(style['background'])}, bold: {rust_bool(style['bold'])}, "
                       f"italic: {rust_bool(style['italic'])}, underline: {rust_bool(style['underline'])}, "
                       f"eol_filled: {rust_bool(style['eol_filled'])}, hidden: {rust_bool(style['hidden'])} }}, "
                       f"// {style['name']}")
        out.append("        ],")
        out.append("    },")
    out.append("];")
    (REPO_ROOT / "rust/editor_core/src/language_data.rs").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def import_macro_rules(tag: str, cache: Path, sources: dict[str, str], ids: dict[str, int]) -> dict:
    """What Notepad++ lets a macro hold."""
    messages = parse_defines([read_text(fetch(tag, "scintilla/include/Scintilla.h", cache, root=""))])
    shortcut = sources["WinControls/shortcut/shortcut.cpp"]

    # recordedMacroStep::isMacroable lists the editor messages in two groups:
    # those that carry text, then those whose parameters are numbers.
    macroable = shortcut[shortcut.index("bool recordedMacroStep::isMacroable() const"):]
    macroable = macroable[:macroable.index("default:")]
    with_text, plain = macroable.split("mtUseSParameter", 1)
    names = lambda block: [name for name in re.findall(r"case (SCI_\w+)\s*:", block)]
    missing = [name for name in names(macroable) + MACRO_MESSAGE_NAMES if name not in messages]
    if missing:
        raise SystemExit(f"editor messages without a number: {', '.join(missing)}")

    # Notepad_plus::command records the menu commands in this list.
    commands = sources["NppCommands.cpp"]
    recorded = commands[re.search(r"if \(_recordingMacro\)\s*switch \(id\)", commands).start():]
    recorded = recorded[:recorded.index("_macro.push_back")]
    command_names = re.findall(r"case (ID[MC]_\w+)\s*:", recorded)
    return {
        "text_messages": [(name, messages[name]) for name in names(with_text)],
        "plain_messages": [(name, messages[name]) for name in names(plain)],
        "commands": [(name, ids[name]) for name in command_names if name in ids],
        "named": [(name, messages[name]) for name in MACRO_MESSAGE_NAMES],
    }


def write_macro_data(header: str, rules: dict) -> None:
    def table(name: str, comment: str, rows: list[tuple[str, int]]) -> list[str]:
        return [f"/// {comment}", f"pub static {name}: &[u32] = &["] + [f"    {value}, // {label}" for label, value in rows] + ["];", ""]

    out = [header]
    out += table("TEXT_MESSAGES", "Editor messages a macro may hold whose last parameter is text.", rules["text_messages"])
    out += table("PLAIN_MESSAGES", "Editor messages a macro may hold whose parameters are numbers.", rules["plain_messages"])
    out += table("RECORDED_COMMANDS", "Menu commands Notepad++ records when they are run while a macro is recorded.", rules["commands"])
    out += ["/// Editor messages referred to by name.", "pub mod sci {"]
    out += [f"    pub const {name.removeprefix('SCI_')}: u32 = {value};" for name, value in rules["named"]]
    out.append("}")
    (REPO_ROOT / "rust/editor_core/src/macro_data.rs").write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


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
    languages = import_languages(args.tag, cache, sources, ids, set(used))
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

    write_language_data(header, languages)
    macro_rules = import_macro_rules(args.tag, cache, sources, ids)
    write_macro_data(header, macro_rules)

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
          f"command ids: {len(used)}, icons: {len(icon_files)}, languages: {len(languages['languages'])}")
    print(f"Language menu entries left out: {', '.join(languages['left_out'])}")
    print(f"macros: {len(macro_rules['text_messages']) + len(macro_rules['plain_messages'])} editor messages, "
          f"{len(macro_rules['commands'])} menu commands")
    return 0


if __name__ == "__main__":
    sys.exit(main())
