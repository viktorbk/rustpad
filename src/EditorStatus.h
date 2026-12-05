#pragma once

#include "editor_core/src/lib.rs.h"

class ScintillaEditBase;

// Reads the document, caret and selection state from the editor and has the
// Rust core turn it into the status bar texts. The encoding is that of the
// document's file; the editor itself always holds UTF-8. The language is the
// Language menu command of the document's language.
editor_core::StatusBarTexts statusBarTexts(const ScintillaEditBase &editor, editor_core::FileEncoding encoding,
                                           int language);
