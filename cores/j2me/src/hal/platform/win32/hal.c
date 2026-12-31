#ifdef _WIN32

#include "hal/platform/win32/hal.h"

#include "hal/platform/win32/charset.h"
#include "hal/platform/win32/net_win32.h"
#include "hal/platform/win32/platform_internal.h"
#include "hal/shared/fs_stdio.h"

#include <stdio.h>
#include <stdlib.h>

bool sm_win32_hal_create(SmWin32Hal **out, const SmWin32HalConfig *config,
                         char *errbuf, size_t errcap)
{
    if (out == NULL) {
        (void)snprintf(errbuf, errcap, "invalid HAL output");
        return false;
    }
    *out = NULL;
    if (config == NULL) {
        (void)snprintf(errbuf, errcap, "invalid Win32 HAL config");
        return false;
    }
    SmWin32Hal *hal = (SmWin32Hal *)calloc(1, sizeof(*hal));
    if (hal == NULL) {
        (void)snprintf(errbuf, errcap, "Win32 HAL allocation");
        return false;
    }
    if (config->window) {
        sm_win32_display_init_struct(&hal->hal.display, hal);
        sm_win32_input_init_struct(&hal->hal.input, hal);
    }
    if (config->audio) {
        char audio_err[128];
        if (!sm_win32_audio_create(&hal->hal.audio, audio_err,
                                   sizeof(audio_err))) {
            hal->hal.audio.ctx = NULL;
        }
    }
    if (config->font) {
        hal->font = sm_win32_font_create();
        if (hal->font != NULL) {
            hal->hal.font.ctx = hal->font;
            hal->hal.font.glyph = sm_win32_font_glyph;
            hal->hal.font.shutdown = sm_win32_font_destroy;
        }
    }
    sm_win32_http_init(&hal->hal.http);
    (void)sm_win32_net_init(&hal->hal.net);
    sm_stdio_fs_init(&hal->hal.fs);
    (void)sm_win32_charset_init(&hal->hal.charset);
    *out = hal;
    return true;
}

void sm_win32_hal_destroy(SmWin32Hal *hal)
{
    if (hal == NULL) {
        return;
    }
    if (hal->hal.input.stop != NULL) {
        hal->hal.input.stop(hal->hal.input.ctx);
    }
    if (hal->hal.display.shutdown != NULL) {
        hal->hal.display.shutdown(hal->hal.display.ctx);
    }
    if (hal->hal.font.shutdown != NULL) {
        hal->hal.font.shutdown(hal->hal.font.ctx);
    }
    sm_win32_audio_destroy(&hal->hal.audio);
    sm_win32_net_shutdown(&hal->hal.net);
    free(hal);
}

SmHal *sm_win32_hal_services(SmWin32Hal *hal)
{
    return hal != NULL ? &hal->hal : NULL;
}

#endif
