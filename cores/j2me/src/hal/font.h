#ifndef J2ME_HAL_FONT_H
#define J2ME_HAL_FONT_H

#include <stdbool.h>
#include <stdint.h>

/* Optional CJK glyph provider.
 *
 * The core runtime keeps the built-in 5x9 ASCII font.  A host/device font
 * backend may supply non-ASCII glyphs as a fixed 10x10 alpha cell; the
 * renderer scales the cell for large fonts.  When no backend is installed,
 * non-ASCII code points keep the existing box fallback.
 */
#define SM_FONT_CJK_CELL 10

typedef struct SmFontGlyph {
    /* Row-major coverage, 0 = transparent, 255 = opaque. */
    uint8_t alpha[SM_FONT_CJK_CELL * SM_FONT_CJK_CELL];
} SmFontGlyph;

typedef bool (*SmFontGlyphFn)(void *user, uint32_t codepoint,
                              SmFontGlyph *out);

/* Optional aggregate for the platform entry.  A backend that has no CJK font
 * leaves glyph == NULL; the core then uses the ASCII font and the box
 * fallback for non-ASCII. */
typedef struct SmHalFont {
    void *ctx;
    SmFontGlyphFn glyph;
    void (*shutdown)(void *ctx);
} SmHalFont;

#endif
