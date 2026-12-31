# Shared CJK font data

`font_cjk_data.h` is a 10x10 1-bit glyph table generated from
`DroidSansFallback.ttf` (AOSP `frameworks/base/data/fonts/`). The font is
distributed under the Apache License 2.0; the full notice is in
`NOTICE.DroidSansFallback.txt`. The generated data is a derived bitmap and is
redistributed under the same notice.

- Source: <https://raw.githubusercontent.com/aosp-mirror/platform_frameworks_base/master/data/fonts/DroidSansFallback.ttf>
- Generator: `tools/gen_cjk_font.py`
- Repertoire: all GBK/GB18030 two-byte code points with a non-empty glyph.
- Format: 10 rows x 10 columns, row-major, MSB first, 13 bytes per glyph.
- Runtime: `hal/shared/font_cjk.c` expands a packed glyph into
  `SmFontGlyph.alpha`; four-byte-only GB18030 characters fall back to the
  core box.
