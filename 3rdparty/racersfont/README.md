# RacersFont

`RacersFont.otf` is **RacersFont** (`RacersFinal.v3.otf`), an open-source recreation and expansion of the
LEGO Racers menu font made in FontForge.

- Author: **Davide Azzaretto ("Envy", GitHub: envyniv)**, copyright (c) 2020
- Source: https://github.com/907470/RacersFont (FontForge source `RacersFont.sfd` and preview there)
- License: **GNU GPL v3.0** (`LICENSE` in this folder, verbatim from that repository). The font is bundled
  unmodified as a data file; the rest of racers-portable keeps its own license.

Used by `miniwin/src/font/hirefont.cpp` to draw the menu text sharply at any display resolution. The iOS
build ships it in the app bundle; other platforms can place it next to the executable or in the game folder
as `RacersFont.otf`, or point `RACERS_FONT_FILE` at another font.
