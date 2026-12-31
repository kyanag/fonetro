# Bundled fonts

`NotoSansSC-VF.ttf` is Noto Sans Simplified Chinese (variable font, OFL-1.1,
Copyright 2014-2021 Adobe / Google). It is bundled so the library shell can
render Chinese game names, paths and search queries on every platform without
depending on system fonts.

The UI is rendered by Dear ImGui (SDL3 + SDLRenderer3 backends, vendored under
`third_party/imgui`). ImGui 1.92's dynamic font atlas rasterizes only the
glyphs that are actually displayed, so no glyph ranges are predeclared and CJK
memory stays proportional to visible text. Font lookup lives in
`src/ui/UiLayer.cpp` (`font_candidates`):

1. `--font <file>` or environment variable `FONETRO_FONT`
2. `<data>/fonts/*`, `<data>/assets/fonts/*` (user drop-in)
3. `assets/fonts/*` next to the executable, two levels above it (build tree),
   or in the source tree (`FONETRO_SOURCE_DIR`)
4. System CJK fonts (Windows `NotoSansSC-VF.ttf` / `msyh.ttc` / `simhei.ttf` /
   `Deng.ttf` / `simsun.ttc`, Linux Noto CJK / WenQuanYi / Droid Sans Fallback,
   Android `/system/fonts/NotoSansCJK-Regular.ttc`)

The first font that ImGui can load is used at three sizes (16 / 20 / 28 px).
If no font file can be loaded at all, ImGui's built-in default (Latin-only)
font is used; Chinese text then shows missing-glyph placeholders. Pass
`--font <path>` to override.
