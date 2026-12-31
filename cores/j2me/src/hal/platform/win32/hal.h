#ifndef J2ME_HAL_PLATFORM_WIN32_HAL_H
#define J2ME_HAL_PLATFORM_WIN32_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <windows.h>

#include "hal/hal.h"

/* Win32 service adapters (layer 1).
 *
 * This factory only assembles the engine-facing SmHal: DIB display, Win32 VK
 * input, WinMM audio, GDI CJK font, Winsock TCP and stdio fs.  It does not own
 * app lifecycle, timeBeginPeriod, menus or the message loop; the Win32 shell in
 * src/shell/win32/ owns those and pumps the HWND returned below.
 */

typedef struct SmWin32Hal SmWin32Hal;

typedef struct SmWin32HalConfig {
    /* Fill display + input adapters.  The shell owns the HWND and passes it
     * through SmDisplayInfo.native_window at display.init time. */
    bool window;
    bool audio;
    bool font;
} SmWin32HalConfig;

bool sm_win32_hal_create(SmWin32Hal **out, const SmWin32HalConfig *config,
                         char *errbuf, size_t errcap);
void sm_win32_hal_destroy(SmWin32Hal *hal);

/* Borrowed for the lifetime of `hal`. */
SmHal *sm_win32_hal_services(SmWin32Hal *hal);

/* Shell window callback -> Win32 VK map -> MIDP input hub push. */
void sm_win32_input_handle_key(SmWin32Hal *hal, WPARAM vk, bool down);

#endif
