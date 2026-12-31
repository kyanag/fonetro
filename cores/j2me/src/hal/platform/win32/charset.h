#ifndef J2ME_HAL_PLATFORM_WIN32_CHARSET_H
#define J2ME_HAL_PLATFORM_WIN32_CHARSET_H

#include "hal/charset.h"

#include <stdbool.h>

/* Windows CJK code-page backend.  The core keeps UTF-8/Latin-1/ASCII/UTF-16;
 * this adapter supplies the GBK/GB18030 mappings through MultiByteToWideChar
 * and WideCharToMultiByte. */
bool sm_win32_charset_init(SmHalCharset *charset);

#endif
