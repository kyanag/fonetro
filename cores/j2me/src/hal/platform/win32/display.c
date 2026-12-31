#ifdef _WIN32

#include "hal/platform/win32/platform_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The Win32 display adapter only owns the DIB surface and paints it into the
 * shell-owned HWND.  Window creation, the message loop and close policy live
 * in src/shell/win32/shell.c. */

static void present_bits(SmWin32Hal *hal);

static void destroy_surface(SmWin32Hal *hal)
{
    if (hal->dib != NULL) {
        DeleteObject(hal->dib);
        hal->dib = NULL;
        hal->bits = NULL;
    }
    if (hal->dc != NULL) {
        ReleaseDC(NULL, hal->dc);
        hal->dc = NULL;
    }
    hal->hwnd = NULL;
}

static bool win_display_init(void *ctx, const SmDisplayInfo *info,
                             char *errbuf, size_t errcap)
{
    SmWin32Hal *hal = (SmWin32Hal *)ctx;
    if (hal == NULL || info == NULL) {
        (void)snprintf(errbuf, errcap, "invalid display context");
        return false;
    }
    HWND hwnd = (HWND)info->native_window;
    if (hwnd == NULL) {
        (void)snprintf(errbuf, errcap,
                       "display requires a shell-owned HWND");
        return false;
    }
    if (info->surface_width <= 0 || info->surface_height <= 0) {
        (void)snprintf(errbuf, errcap, "invalid surface size");
        return false;
    }
    if (hal->hwnd == hwnd && hal->bits != NULL) {
        return true;
    }
    destroy_surface(hal);
    hal->hwnd = hwnd;
    hal->width = info->surface_width;
    hal->height = info->surface_height;

    memset(&hal->bmi, 0, sizeof(hal->bmi));
    hal->bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    hal->bmi.bmiHeader.biWidth = hal->width;
    hal->bmi.bmiHeader.biHeight = -hal->height; /* top-down */
    hal->bmi.bmiHeader.biPlanes = 1;
    hal->bmi.bmiHeader.biBitCount = 32;
    hal->bmi.bmiHeader.biCompression = BI_RGB;
    hal->dc = GetDC(NULL);
    if (hal->dc == NULL) {
        (void)snprintf(errbuf, errcap, "GetDC failed");
        destroy_surface(hal);
        return false;
    }
    hal->dib = CreateDIBSection(hal->dc, &hal->bmi, DIB_RGB_COLORS,
                                (void **)&hal->bits, NULL, 0);
    if (hal->dib == NULL || hal->bits == NULL) {
        (void)snprintf(errbuf, errcap, "CreateDIBSection failed");
        destroy_surface(hal);
        return false;
    }
    return true;
}

static void present_bits(SmWin32Hal *hal)
{
    if (hal == NULL || hal->hwnd == NULL || hal->bits == NULL) {
        return;
    }
    RECT client;
    GetClientRect(hal->hwnd, &client);
    int cw = client.right - client.left;
    int ch = client.bottom - client.top;
    if (cw <= 0 || ch <= 0) {
        return;
    }
    int scale_x = cw / hal->width;
    int scale_y = ch / hal->height;
    int scale = scale_x < scale_y ? scale_x : scale_y;
    if (scale < 1) {
        scale = 1;
    }
    int dw = hal->width * scale;
    int dh = hal->height * scale;
    int dx = (cw - dw) / 2;
    int dy = (ch - dh) / 2;
    HDC dc = GetDC(hal->hwnd);
    if (dc == NULL) {
        return;
    }
    RECT all = {0, 0, cw, ch};
    FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, dx, dy, dw, dh, 0, 0, hal->width, hal->height,
                  hal->bits, &hal->bmi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(hal->hwnd, dc);
}

static bool win_display_present(void *ctx, const uint32_t *argb,
                                const SmRect *dirty)
{
    (void)dirty; /* Win32 always presents the full DIB. */
    SmWin32Hal *hal = (SmWin32Hal *)ctx;
    if (hal == NULL || argb == NULL || hal->bits == NULL) {
        return false;
    }
    size_t count = (size_t)hal->width * (size_t)hal->height;
    for (size_t i = 0; i < count; i++) {
        hal->bits[i] = argb[i] & 0x00FFFFFFu;
    }
    present_bits(hal);
    return true;
}

static void win_display_shutdown(void *ctx)
{
    SmWin32Hal *hal = (SmWin32Hal *)ctx;
    if (hal != NULL) {
        destroy_surface(hal);
    }
}

void sm_win32_display_init_struct(SmHalDisplay *display, SmWin32Hal *hal)
{
    display->ctx = hal;
    display->init = win_display_init;
    display->present = win_display_present;
    display->shutdown = win_display_shutdown;
}

#endif
