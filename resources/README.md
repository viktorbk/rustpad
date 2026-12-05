# Resources

`icons/` and `icons.qrc` are written by `tools/import_notepad_plus_plus.py`.
The icons are Notepad++'s own standard toolbar and tab bar icons, copied
unchanged from its source tree at the release tag named in `icons.qrc`.
Notepad++ is licensed GPL-3.0-or-later, and so are these files.

Do not edit them by hand; run the import script again to refresh them.

`fonts/DejaVuSansMono-Bold.ttf` is the bold face of the editor's font, from the
DejaVu fonts 2.37 release (<https://dejavu-fonts.github.io>), unchanged; its
licence is in `fonts/DejaVu-LICENSE.txt`. Qt for WebAssembly brings the regular
face itself but no bold one, and it does not fake bold for fixed-width fonts,
so highlighted keywords would otherwise not be bold. `fonts.qrc` lists it.
