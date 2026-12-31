#ifndef J2ME_HAL_SHARED_FONT_CJK_H
#define J2ME_HAL_SHARED_FONT_CJK_H

#include "hal/font.h"

/* 10x10 1-bit CJK glyph table generated from DroidSansFallback (Apache-2.0).
 * Only code points present in the GBK/GB18030 two-byte repertoire are embedded;
 * four-byte GB18030 characters fall back to the core box.  Shared by the
 * libretro core and the ESP32 device HAL. */
void sm_cjk_font_init(SmHalFont *font);

#endif
