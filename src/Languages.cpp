#include "Languages.h"

#include "editor_core/src/lib.rs.h"

#include <ILexer.h>
#include <Lexilla.h>
#include <Scintilla.h>
#include <ScintillaEditBase.h>

#include <cstdint>
#include <string>

namespace languages {

void attachLexer(ScintillaEditBase &editor, int language)
{
    const editor_core::LanguageSetup setup = editor_core::language_setup(static_cast<std::uint32_t>(language));

    // The document takes over the lexer; without one the text is plain.
    Scintilla::ILexer5 *lexer = setup.lexer.empty() ? nullptr : CreateLexer(std::string(setup.lexer).c_str());
    editor.send(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(lexer));
    for (const editor_core::KeywordList &list : setup.keywords)
        editor.sends(SCI_SETKEYWORDS, list.index, std::string(list.words).c_str());
    // What counts as a word (for double-clicks and Ctrl+arrow) also lives in
    // the document; a few languages have their own idea of it.
    editor.send(SCI_SETCHARSDEFAULT);
    if (!setup.word_chars.empty())
        editor.sends(SCI_SETWORDCHARS, 0, std::string(setup.word_chars).c_str());
    for (const editor_core::LexerProperty &property : setup.properties) {
        const std::string name(property.name);
        const std::string value(property.value);
        editor.send(SCI_SETPROPERTY, reinterpret_cast<uptr_t>(name.c_str()), reinterpret_cast<sptr_t>(value.c_str()));
    }
    // Forget what the previous lexer worked out. That leaves the text counted
    // as styled (all plain), which is right without a lexer. With one, the
    // text is marked as not styled yet, and the lexer then works through it
    // as it comes into view; SCI_COLOURISE would do a big file all at once.
    editor.send(SCI_CLEARDOCUMENTSTYLE);
    if (lexer)
        editor.send(SCI_STARTSTYLING, 0);
}

void applyStyles(ScintillaEditBase &editor, int language)
{
    const editor_core::LanguageSetup setup = editor_core::language_setup(static_cast<std::uint32_t>(language));
    for (const editor_core::TextStyle &style : setup.styles) {
        if (style.has_foreground)
            editor.send(SCI_STYLESETFORE, style.id, style.foreground);
        if (style.has_background)
            editor.send(SCI_STYLESETBACK, style.id, style.background);
        editor.send(SCI_STYLESETBOLD, style.id, style.bold);
        editor.send(SCI_STYLESETITALIC, style.id, style.italic);
        editor.send(SCI_STYLESETUNDERLINE, style.id, style.underline);
        editor.send(SCI_STYLESETEOLFILLED, style.id, style.eol_filled);
        editor.send(SCI_STYLESETVISIBLE, style.id, !style.hidden);
    }
}

} // namespace languages
