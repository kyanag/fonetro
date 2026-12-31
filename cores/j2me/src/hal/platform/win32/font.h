#ifndef J2ME_HAL_PLATFORM_WIN32_FONT_H
#define J2ME_HAL_PLATFORM_WIN32_FONT_H

#include "hal/font.h"

typedef struct SmWin32Font SmWin32Font;

/* Optional Windows GDI CJK font.  Returns NULL when GDI cannot create a
 * usable font/device context. */
SmWin32Font *sm_win32_font_create(void);
void sm_win32_font_destroy(void *user);
bool sm_win32_font_glyph(void *user, uint32_t codepoint, SmFontGlyph *out);

#endif
