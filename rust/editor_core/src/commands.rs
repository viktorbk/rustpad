//! Menu and toolbar definitions.
//!
//! The structure, labels and shortcuts are Notepad++'s own (`menu_data.rs`,
//! generated from its sources). This module applies what has to differ for an
//! app that is not Notepad++ and runs in a browser.

use crate::ffi::{MenuEntry, MenuEntryKind, ToolbarEntry};
use crate::menu_data::{MENU, TOOLBAR, id};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum RowKind {
    Submenu,
    Command,
    Separator,
}

pub struct MenuRow {
    pub depth: u8,
    pub kind: RowKind,
    pub id: u32,
    pub label: &'static str,
    pub shortcut: &'static str,
    /// The key is handled by the editing component, not by the menu.
    pub editor_key: bool,
}

pub struct ToolbarRow {
    /// Command id; 0 is a separator.
    pub id: u32,
    pub icon: &'static str,
}

/// Commands about Notepad++ itself (its web sites, updater, command line).
const HIDDEN: &[u32] = &[
    id::IDM_CMDLINEARGUMENTS,
    id::IDM_HOMESWEETHOME,
    id::IDM_PROJECTPAGE,
    id::IDM_ONLINEDOCUMENT,
    id::IDM_FORUM,
    id::IDM_UPDATE_NPP,
    id::IDM_CONFUPDATERPROXY,
];

/// Notepad++ names itself here ("About Notepad++"); so does this app. Its
/// "Debug Info..." describes a Windows installation, so that line shows this
/// app's version instead: the crate's, which `tools/publish.ps1` raises for
/// every published build.
const LABELS: &[(u32, &str)] = &[
    (id::IDM_ABOUT, "About RustPad++"),
    (id::IDM_DEBUGINFO, concat!("Version ", env!("CARGO_PKG_VERSION"))),
];

/// The browser keeps Ctrl+N, Ctrl+W, Ctrl+Shift+W and Ctrl+Page up/down for
/// its own windows and tabs, so these commands get keys a page can receive.
const BROWSER_SHORTCUTS: &[(u32, &str)] = &[
    (id::IDM_FILE_NEW, "Ctrl+Alt+N"),
    (id::IDM_FILE_CLOSE, "Ctrl+Alt+W"),
    (id::IDM_FILE_CLOSEALL, "Ctrl+Alt+Shift+W"),
    (id::IDM_VIEW_TAB_NEXT, "Ctrl+Alt+Page down"),
    (id::IDM_VIEW_TAB_PREV, "Ctrl+Alt+Page up"),
];

/// Cut, copy and paste keys must reach the editing component directly: the
/// browser only hands over clipboard data for its own key events.
const EXTRA_EDITOR_KEYS: &[u32] = &[id::IDM_EDIT_CUT, id::IDM_EDIT_COPY, id::IDM_EDIT_PASTE];

pub fn menu_entries() -> Vec<MenuEntry> {
    let mut entries: Vec<MenuEntry> = Vec::with_capacity(MENU.len());

    for row in MENU {
        if row.kind == RowKind::Command && HIDDEN.contains(&row.id) {
            continue;
        }
        // Hiding commands can leave a separator at the end of a submenu.
        if entries.last().is_some_and(|last| last.kind == MenuEntryKind::Separator && last.depth > row.depth) {
            entries.pop();
        }
        if row.kind == RowKind::Separator && !separator_belongs_after(entries.last(), row.depth) {
            continue;
        }

        let shortcut = lookup(BROWSER_SHORTCUTS, row.id).unwrap_or(row.shortcut);
        let editor_key = row.editor_key || EXTRA_EDITOR_KEYS.contains(&row.id);
        entries.push(MenuEntry {
            depth: row.depth,
            kind: match row.kind {
                RowKind::Submenu => MenuEntryKind::Submenu,
                RowKind::Command => MenuEntryKind::Command,
                RowKind::Separator => MenuEntryKind::Separator,
            },
            id: row.id,
            label: lookup(LABELS, row.id).unwrap_or(row.label).to_owned(),
            shortcut: shortcut.to_owned(),
            key_sequence: if editor_key { String::new() } else { qt_key_sequence(shortcut) },
        });
    }

    while entries.last().is_some_and(|last| last.kind == MenuEntryKind::Separator) {
        entries.pop();
    }
    entries
}

pub fn toolbar_entries() -> Vec<ToolbarEntry> {
    TOOLBAR
        .iter()
        .map(|button| ToolbarEntry {
            id: button.id,
            icon: button.icon.to_owned(),
            tooltip: MENU
                .iter()
                .find(|row| row.kind == RowKind::Command && row.id == button.id && button.id != 0)
                .map(|row| row.label.replace('&', ""))
                .unwrap_or_default(),
        })
        .collect()
}

fn lookup(table: &[(u32, &'static str)], id: u32) -> Option<&'static str> {
    table.iter().find(|(key, _)| *key == id).map(|(_, value)| *value)
}

/// A separator is kept only between two items of the same submenu.
fn separator_belongs_after(previous: Option<&MenuEntry>, depth: u8) -> bool {
    match previous {
        None => false,
        Some(entry) if entry.kind == MenuEntryKind::Separator => entry.depth != depth,
        // A submenu header one level up means the separator would come first.
        Some(entry) => !(entry.kind == MenuEntryKind::Submenu && entry.depth < depth),
    }
}

/// Converts Notepad++'s shortcut wording to the form Qt parses, or returns an
/// empty string for keys this app does not bind (the numeric keypad).
fn qt_key_sequence(shortcut: &str) -> String {
    let mut parts: Vec<&str> = shortcut.split('+').collect();
    let Some(key) = parts.pop().filter(|key| !key.is_empty()) else {
        return String::new();
    };
    let key = match key {
        "Page down" => "PgDown",
        "Page up" => "PgUp",
        "DEL" => "Del",
        "INS" => "Ins",
        "Spacebar" => "Space",
        "Enter" => "Return",
        other if other.starts_with("Num") => return String::new(),
        other => other,
    };
    parts.push(key);
    parts.join("+")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn top_level_labels() -> Vec<String> {
        menu_entries().into_iter().filter(|entry| entry.depth == 0).map(|entry| entry.label).collect()
    }

    fn command(id: u32) -> MenuEntry {
        menu_entries()
            .into_iter()
            .find(|entry| entry.kind == MenuEntryKind::Command && entry.id == id)
            .expect("command is in the menu")
    }

    #[test]
    fn top_level_menus_match_notepad_plus_plus() {
        assert_eq!(
            top_level_labels(),
            ["&File", "&Edit", "&Search", "&View", "E&ncoding", "&Language", "Se&ttings", "T&ools", "&Macro",
             "&Run", "&Plugins", "&Window", "&?"]
        );
    }

    #[test]
    fn menu_starts_with_file_new() {
        let entries = menu_entries();
        assert_eq!(entries[0].kind, MenuEntryKind::Submenu);
        assert_eq!(entries[1].id, id::IDM_FILE_NEW);
        assert_eq!(entries[1].label, "&New");
        assert_eq!(entries[1].depth, 1);
    }

    #[test]
    fn browser_reserved_keys_are_replaced() {
        assert_eq!(command(id::IDM_FILE_NEW).shortcut, "Ctrl+Alt+N");
        assert_eq!(command(id::IDM_FILE_NEW).key_sequence, "Ctrl+Alt+N");
        assert_eq!(command(id::IDM_VIEW_TAB_NEXT).shortcut, "Ctrl+Alt+Page down");
        assert_eq!(command(id::IDM_VIEW_TAB_NEXT).key_sequence, "Ctrl+Alt+PgDown");
    }

    #[test]
    fn editor_keys_are_shown_but_not_bound() {
        for (id, shortcut) in [
            (id::IDM_EDIT_UNDO, "Ctrl+Z"),
            (id::IDM_EDIT_CUT, "Ctrl+X"),
            (id::IDM_EDIT_COPY, "Ctrl+C"),
            (id::IDM_EDIT_PASTE, "Ctrl+V"),
            (id::IDM_EDIT_SELECTALL, "Ctrl+A"),
        ] {
            let entry = command(id);
            assert_eq!(entry.shortcut, shortcut);
            assert_eq!(entry.key_sequence, "");
        }
    }

    #[test]
    fn keypad_shortcuts_are_shown_but_not_bound() {
        let zoom_in = command(id::IDM_VIEW_ZOOMIN);
        assert_eq!(zoom_in.shortcut, "Ctrl+Num +");
        assert_eq!(zoom_in.key_sequence, "");
    }

    #[test]
    fn notepad_plus_plus_site_and_updater_commands_are_hidden() {
        let entries = menu_entries();
        assert!(HIDDEN.iter().all(|hidden| entries.iter().all(|entry| entry.id != *hidden)));
        assert_eq!(command(id::IDM_ABOUT).label, format!("About {}", crate::APP_NAME));
    }

    #[test]
    fn the_version_takes_the_place_of_debug_info() {
        let label = command(id::IDM_DEBUGINFO).label;
        let version = label.strip_prefix("Version ").expect("the label starts with \"Version \"");
        assert_eq!(version, env!("CARGO_PKG_VERSION"));
        // Three numbers: tools/publish.ps1 raises the last one.
        let parts: Vec<&str> = version.split('.').collect();
        assert!(parts.len() == 3 && parts.iter().all(|part| part.parse::<u32>().is_ok()), "{version}");
    }

    #[test]
    fn separators_only_sit_between_items() {
        let entries = menu_entries();
        for (index, entry) in entries.iter().enumerate() {
            if entry.kind != MenuEntryKind::Separator {
                continue;
            }
            let previous = &entries[index - 1];
            let next = entries.get(index + 1).expect("no separator at the very end");
            assert!(previous.depth >= entry.depth && previous.kind != MenuEntryKind::Separator, "row {index}");
            assert!(next.depth >= entry.depth, "separator ends a submenu at row {index}");
        }
    }

    #[test]
    fn every_toolbar_button_has_a_menu_command_and_tooltip() {
        let buttons = toolbar_entries();
        assert_eq!(buttons.iter().filter(|button| button.id != 0).count(), 32);
        for button in buttons.iter().filter(|button| button.id != 0) {
            assert!(!button.tooltip.is_empty() && !button.tooltip.contains('&'), "{}", button.id);
            assert!(!button.icon.is_empty());
        }
        assert_eq!(buttons[0].tooltip, "New");
        assert_eq!(buttons[0].icon, "newFile");
    }
}
