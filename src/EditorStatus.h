#pragma once

#include "editor_core/src/lib.rs.h"

class ScintillaEditBase;

// Reads the document, caret and selection state from the editor and has the
// Rust core turn it into the status bar texts.
editor_core::StatusBarTexts statusBarTexts(const ScintillaEditBase &editor);
