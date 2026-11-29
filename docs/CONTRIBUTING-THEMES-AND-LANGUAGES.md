# Adding a theme or a language

Neither needs a C++ change.

## A new theme

1. Copy `shell/themes/revive-dark.json` to a new file, e.g. `mytheme.json`. The file name without
   `.json` is the theme id.
2. Edit it:

   ```json
   {
       "name": "my theme",
       "colors": {
           "background": "#050806",
           "panel": "#0b120d",
           "accent": "#39ff88",
           "text": "#c9e8d3",
           "dim": "#6f8f7a"
       },
       "font": { "mono": "JetBrains Mono" }
   }
   ```

   - `background`: the window and tile fill; also the text colour on an accent-filled button.
   - `panel`: the status bar, quick settings, dock and tiles.
   - `accent`: highlights and the clock. `text`: normal text. `dim`: secondary text and borders.
   - Colours are `#rrggbb`. A missing or invalid key keeps the built-in value (the original dark look);
     a file that is not valid JSON is ignored.
3. Put it in `~/.local/share/revive/themes/` on the phone (`$XDG_DATA_HOME/revive/themes`). Files in
   `/usr/share/revive/themes/` ship with the image; a file in your home with the same name overrides them.
4. Open quick settings and tap the `theme <name>` chip: it cycles through all themes, and the new file
   is picked up each time the shade opens, with no restart or rebuild. The choice is remembered.

To ship a theme with the image, add the file to `shell/themes/` and to the `install(FILES ...)` line in
`shell/CMakeLists.txt`.

## A new language

Needs `lupdate` and `lrelease` (Debian: `qt6-l10n-tools`; the CMake build also needs `qt6-tools-dev` for `find_package(Qt6 ... LinguistTools)`).

1. From `shell/`: `lupdate qml src -ts i18n/revive-shell_xx.ts` (`xx` = the language code, e.g. `de`).
   This collects every `qsTr()` string.
2. Translate it in Qt Linguist (`linguist i18n/revive-shell_xx.ts`) or by editing the `<translation>`
   elements. Keep `%1` placeholders. The decorative glyphs and the name "revive" are not translated.
3. Add `i18n/revive-shell_xx.ts` to `TS_FILES` in `qt_add_translations(...)` in `shell/CMakeLists.txt`.
4. Build. The compiled `.qm` is embedded in the shell, so the language appears in the quick settings
   `language <code>` chip, and switching is live. The launcher also shows `Name[xx_YY]`, then `Name[xx]`,
   from `.desktop` files, falling back to `Name`.

The home screen date uses Qt's own day and month names for the code, so `xx` must be a valid locale
language (`ka`, `de`, ...). The glyphs for the language must exist in an installed font; the monospace
theme font is only the first choice, Qt falls back to other fonts for missing characters.
