#pragma once

class ScintillaEditBase;

// Syntax highlighting. A language is identified by the Language menu command
// that selects it (cmd::IDM_LANG_SQL, ...); cmd::IDM_LANG_TEXT is a document
// without a language. What each language consists of comes from the Rust core.
namespace languages {

// Gives the document the editor points at the lexer and keywords of a
// language. Scintilla keeps these with the document.
void attachLexer(ScintillaEditBase &editor, int language);

// Sets the colours and font styles of a language's kinds of text. Scintilla
// keeps these with the editor, not the document, so they have to be set again
// whenever a document in another language is shown.
void applyStyles(ScintillaEditBase &editor, int language);

} // namespace languages
