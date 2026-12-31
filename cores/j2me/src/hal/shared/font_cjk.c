#include "hal/shared/font_cjk.h"

#include "hal/shared/font_cjk_data.h"

#include <string.h>

#define SM_CJK_FONT_WIDTH 10u
#define SM_CJK_FONT_HEIGHT 10u

static bool shared_cjk_glyph(void *ctx, uint32_t codepoint, SmFontGlyph *out)
{
    (void)ctx;
    if (out == NULL || codepoint > 0xFFFFu ||
        codepoint < 0x80u) {
        return false;
    }
    size_t lo = 0;
    size_t hi = SM_CJK_FONT_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t value = kCjkCodepoints[mid];
        if (value < codepoint) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo >= SM_CJK_FONT_COUNT || kCjkCodepoints[lo] != codepoint) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const uint8_t *glyph = kCjkGlyphs[lo];
    for (unsigned y = 0; y < SM_CJK_FONT_HEIGHT; y++) {
        for (unsigned x = 0; x < SM_CJK_FONT_WIDTH; x++) {
            unsigned bit = y * SM_CJK_FONT_WIDTH + x;
            if ((glyph[bit >> 3] & (uint8_t)(0x80u >> (bit & 7u))) != 0) {
                out->alpha[y * SM_FONT_CJK_CELL + x] = 255;
            }
        }
    }
    return true;
}

void sm_cjk_font_init(SmHalFont *font)
{
    if (font == NULL) {
        return;
    }
    font->ctx = NULL;
    font->glyph = shared_cjk_glyph;
    font->shutdown = NULL;
}
