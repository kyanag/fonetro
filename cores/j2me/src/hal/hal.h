#ifndef J2ME_HAL_HAL_H
#define J2ME_HAL_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Platform boundary for the portable C runtime.
 *
 * The runtime core (classfile/, vm/, common/) must not include ESP-IDF, SDL,
 * Windows or Android headers.  A host or board build implements these
 * interfaces in its own directory and links them into the executable.
 *
 * The runtime services are separate headers so a backend only has to
 * include what it implements:
 *
 *   display.h  ARGB8888 surface -> panel (convert/scale/dirty rects)
 *   input.h    physical sources -> one normalized MIDP key stream
 *   audio.h    mono s16 mixer output -> device
 *   fs.h       read-only blob access for the JAR (+ app-private dirs)
 *   http.h     high-level HTTP(S) request/response (blocking)
 *   net.h      raw TCP client for MIDP SocketConnection
 *   font.h     optional CJK glyph provider (ASCII font stays in core)
 *   charset.h  optional CJK code-page conversion (GBK/GB18030)
 *
 * The remaining seams stay separate:
 *
 *   thread.h   OS threads/mutexes/condition variables + monotonic/wall clock
 *   rms.h      RecordStore persistence (named load/save/delete/list)
 *
 * Keep these headers zero-platform: no windows.h, SDL, ESP-IDF, FreeRTOS or
 * Java headers may leak into them.
 */

#include "hal/audio.h"
#include "hal/charset.h"
#include "hal/display.h"
#include "hal/font.h"
#include "hal/fs.h"
#include "hal/http.h"
#include "hal/input.h"
#include "hal/net.h"

/* Optional aggregate for platforms that prefer one box.  The individual
 * structs are independent and may also be passed around separately. */
typedef struct SmHal {
    SmHalDisplay display;
    SmHalInput input;
    SmHalAudio audio;
    SmHalFs fs;
    SmHalHttp http;
    SmHalNet net;
    SmHalFont font;
    SmHalCharset charset;
} SmHal;

#endif
