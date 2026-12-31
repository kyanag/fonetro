# Cover and icon resources

Fonetro resolves a game's cover at render time (see `src/ui/CoverAssets.cpp`).
Put image files in `<data>/covers/` (override with `--covers-dir <dir>`);
`.png`, `.jpg`, `.jpeg`, `.bmp` and `.webp` are supported when SDL3_image is
available, otherwise `.bmp` only.

Lookup priority for a library entry:

1. `GameEntry::icon` (editable in `library.json`):
   - a direct path to an existing image file, or
   - a key relative to the covers directory: `cover:<key>` / `cover/<key>`
     resolves `<covers>/<key>[.png|.jpg|.jpeg|.bmp|.webp]`.
2. Content hash: `<covers>/<content_hash>.<ext>` and
   `<covers>/<core_id>/<content_hash>.<ext>`.
3. Display name: `<covers>/<name>.<ext>` and
   `<covers>/<core_id>/<name>.<ext>`.
4. Sibling of the content file: `<content_without_ext>.<ext>`.

When no cover is found the grid draws a built-in pixel-art feature-phone /
cartridge icon tinted by core and tagged with the extension badge, so the
library never shows an empty tile.
