#ifndef J2ME_HAL_DISPLAY_H
#define J2ME_HAL_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Display seam.
 *
 * The engine always renders one 240x320 ARGB8888 surface (0xAARRGGBB, stride
 * == surface_width).  Golden hashes are computed on that surface.  A backend
 * may convert to RGB565, scale, letterbox, rotate, or send dirty rectangles,
 * but none of that may feed back into the engine pixels.
 *
 * The virtual keypad is a presentation-layer overlay: it must never be drawn
 * into the engine surface, because golden tests hash those pixels.
 */

typedef struct SmRect {
    int x;
    int y;
    int width;
    int height;
} SmRect;

typedef struct SmDisplayInfo {
    int panel_width;
    int panel_height;
    /* Engine surface; the runtime currently fixes this to 240x320. */
    int surface_width;
    int surface_height;
    /* Optional shell-owned native window/surface.  Win32 passes HWND,
     * Android passes ANativeWindow*, ESP32 leaves it NULL.  The display
     * adapter presents into this handle; it must not own the top-level
     * window or the app lifecycle. */
    void *native_window;
    /* True when present() may receive a partial rectangle.  False means the
     * backend wants full frames and will ignore/expand dirty. */
    bool supports_dirty_rect;
} SmDisplayInfo;

typedef struct SmHalDisplay {
    void *ctx;
    /* One-time init.  `info` is read-only and owned by the caller.  Returns
     * false with an ASCII diagnostic on failure. */
    bool (*init)(void *ctx, const SmDisplayInfo *info, char *errbuf,
                 size_t errcap);
    /* Presents one frame.  dirty == NULL means the whole surface.  dirty is
     * in surface coordinates and the backend must clip it.  Returns false when
     * the frame was deliberately dropped (for example the SPI bus is still
     * busy); the engine keeps running and the next present sends the current
     * surface. */
    bool (*present)(void *ctx, const uint32_t *argb, const SmRect *dirty);
    void (*shutdown)(void *ctx);
} SmHalDisplay;

#endif
