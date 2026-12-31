#ifndef J2ME_HAL_INPUT_H
#define J2ME_HAL_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Input seam and the portable input hub contract.
 *
 * Every source (Win32 window, scripted --keys, GPIO, touch, USB HID) normalizes
 * physical input to a MIDP keyCode and pushes it through one hub.  The engine
 * only ever sees this single ordered stream; it never sees scan codes, touch
 * coordinates or HID usages.
 *
 * Keymap ownership: the physical -> MIDP table belongs to the source adapter
 * (Win32 VK / GPIO pin / HID usage).  docs/keymap.md is the canonical default
 * table.  The MIDP keyCode -> gameAction/stateBit mapping stays in vm/lcdui.c.
 */

typedef enum SmKeyAction {
    SM_KEY_PRESSED = 0,
    SM_KEY_RELEASED = 1,
    SM_KEY_REPEATED = 2
} SmKeyAction;

typedef enum SmKeySource {
    SM_KEY_SOURCE_HOST = 0, /* PC window / hardware keyboard */
    SM_KEY_SOURCE_SCRIPT,   /* --keys / recorded replay */
    SM_KEY_SOURCE_GPIO,
    SM_KEY_SOURCE_TOUCH,
    SM_KEY_SOURCE_USB_HID,
    SM_KEY_SOURCE_COUNT
} SmKeySource;

typedef struct SmInputEvent {
    int32_t key_code;  /* final MIDP keyCode, never a physical code */
    SmKeyAction action;
    uint8_t source;    /* SmKeySource */
    uint8_t source_id; /* instance within a source class (0..N) */
    uint32_t seq;      /* assigned by sm_input_hub_push(), monotonic */
    uint32_t time_ms;  /* source timestamp; trace/ordering aid only */
} SmInputEvent;

/* Platform input backend -> hub.  The backend owns its scanning/tasks and
 * calls push for every normalized event.  It must not call guest code and
 * must not block the VM. */
typedef bool (*SmInputPushFn)(void *user, const SmInputEvent *event);

typedef struct SmHalInput {
    void *ctx;
    /* Starts all sources owned by this backend.  `start` must be called from
     * the VM/host thread; source tasks may push from other threads. */
    bool (*start)(void *ctx, SmInputPushFn push, void *user, char *errbuf,
                  size_t errcap);
    void (*stop)(void *ctx);
} SmHalInput;

/* Portable hub (implementation: src/common/input_hub.c).
 *
 * The hub merges repeated presses from multiple sources, releases held keys
 * when a source disappears or the app goes to background, keeps a fixed ring
 * queue, and assigns seq.  The VM drains it once per frame and dispatches
 * events in seq order with sm_lcdui_dispatch_key(). */
typedef struct SmInputHub SmInputHub;

SmInputHub *sm_input_hub_create(int queue_capacity);
void sm_input_hub_destroy(SmInputHub *hub);

/* Any source task/callback may call this.  Never calls guest code. */
bool sm_input_hub_push(SmInputHub *hub, const SmInputEvent *event);

/* VM thread only.  Returns the number of events written to out (<= max). */
int sm_input_hub_drain(SmInputHub *hub, SmInputEvent *out, int max);

/* Releases every key held by one source instance (or all sources).  Generates
 * the necessary release events; never synthesizes presses. */
void sm_input_hub_release_instance(SmInputHub *hub, uint8_t source,
                                   uint8_t source_id);
void sm_input_hub_release_all(SmInputHub *hub);

/* false drops all held keys and makes GameCanvas.getKeyStates() return 0;
 * true starts with a clean pressed/latched state. */
void sm_input_hub_set_visible(SmInputHub *hub, bool visible);

/* Number of events dropped because the ring was full.  Diagnostics/tests. */
uint64_t sm_input_hub_dropped(const SmInputHub *hub);

#endif
