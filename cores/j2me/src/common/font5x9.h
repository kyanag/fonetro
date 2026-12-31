#ifndef J2ME_COMMON_FONT5X9_H
#define J2ME_COMMON_FONT5X9_H

#include <stdint.h>

#define SM_FONT5X9_WIDTH 5
#define SM_FONT5X9_HEIGHT 9
#define SM_FONT5X9_ADVANCE 6
#define SM_FONT5X9_ABOVE_BASELINE 7
#define SM_FONT5X9_BASELINE 7
#define SM_FONT5X9_HEIGHT_PX 10

/* Returns nine row bytes for ASCII 32..126, or a box for other code points. */
const uint8_t *sm_font5x9_glyph(uint32_t codepoint);

#endif
