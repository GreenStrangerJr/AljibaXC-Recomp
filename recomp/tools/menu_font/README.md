# menu_font

Builds `recomp/host/native_menu_glyphs.inc`: where each letter of the game's menu
font sits in its own label textures (coordinates only), and the RECOMP SETTINGS
labels per language (`strings.py`). The host reads the pixels from the player's
disc at run time; no game data is stored in the repository.

    python extract.py ../../../tests/assets     # the disc's res/psp/<lang>/ files, copied there
    python gen_table.py                          # writes ../../host/native_menu_glyphs.inc

Needs Python 3 with Pillow and NumPy. `atlas.py` cuts the labels into letters
(it knows each row's text, `langtext.py`); `fonts.py`/`compose.py` render previews.
Letters a language never uses come from the language whose font weight is closest;
digits and ? ! from the name-entry font (menu04).

Also: `kern.py` measures how far apart the game sets each pair of letters in its own
words (labels use that, 2 otherwise), and each letter gets `dy` when its source row
sits higher or lower than the font's usual baseline. `desccut.py` cuts CONTROL
METHOD's descriptions (key_c02) into letters for ANALOG + BUTTONS' description
(`descpreview.py <L folder> out.png` shows it); `gen_save.py` adds the save
messages afterwards (run it after `gen_table.py`).
