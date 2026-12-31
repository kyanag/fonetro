#ifndef J2ME_HAL_PLATFORM_WIN32_INTERNAL_H
#define J2ME_HAL_PLATFORM_WIN32_INTERNAL_H

#include <windows.h>

#include "common/keymap.h"
#include "hal/hal.h"
#include "hal/input.h"
#include "hal/platform/win32/font.h"
#include "hal/platform/win32/hal.h"
#include "hal/platform/win32/http_win32.h"

typedef struct SmWin32Keymap {
    uint8_t count[SM_KEYMAP_ACTION_COUNT];
    uint32_t vk[SM_KEYMAP_ACTION_COUNT][SM_KEYMAP_KEYS_MAX];
} SmWin32Keymap;

/* One Win32 service context shared by the display, input and HAL factory.
 * The HWND is created and owned by the shell; display.init receives it via
 * SmDisplayInfo.native_window and input.start attaches a push sink.  The
 * shell owns message dispatch and calls sm_win32_input_handle_key(). */
struct SmWin32Hal {
    HWND hwnd;
    HDC dc;
    HBITMAP dib;
    uint32_t *bits;
    BITMAPINFO bmi;
    int width;
    int height;
    SmInputPushFn input_push;
    void *input_user;
    SmWin32Keymap keymap;
    SmWin32Font *font;
    SmHal hal;
};

void sm_win32_display_init_struct(SmHalDisplay *display, SmWin32Hal *hal);
void sm_win32_input_init_struct(SmHalInput *input, SmWin32Hal *hal);
void sm_win32_input_set_keymap(SmWin32Hal *hal, const SmKeymap *keymap);

bool sm_win32_audio_create(SmHalAudio *audio, char *errbuf, size_t errcap);
void sm_win32_audio_destroy(SmHalAudio *audio);

#endif
