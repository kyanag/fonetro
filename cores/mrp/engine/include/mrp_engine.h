#ifndef MRP_ENGINE_H
#define MRP_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * T9 keypad codes. These values are identical to the Mythroad MR_KEY_* enum
 * (header/types.h) and are the *only* input the engine accepts. Platform
 * shells (Win32/SDL, Android touch, ESP32 GPIO/HID) are responsible for
 * translating their own input into these codes.
 */
typedef enum {
    MRP_KEY_0 = 0,
    MRP_KEY_1,
    MRP_KEY_2,
    MRP_KEY_3,
    MRP_KEY_4,
    MRP_KEY_5,
    MRP_KEY_6,
    MRP_KEY_7,
    MRP_KEY_8,
    MRP_KEY_9,
    MRP_KEY_STAR,
    MRP_KEY_POUND,
    MRP_KEY_UP,
    MRP_KEY_DOWN,
    MRP_KEY_LEFT,
    MRP_KEY_RIGHT,
    MRP_KEY_POWER,
    MRP_KEY_SOFTLEFT,
    MRP_KEY_SOFTRIGHT,
    MRP_KEY_SEND,
    MRP_KEY_SELECT,
    MRP_KEY_VOLUME_UP,
    MRP_KEY_VOLUME_DOWN,
    MRP_KEY_CLEAR,
    MRP_KEY_A,
    MRP_KEY_B,
    MRP_KEY_CAPTURE,
    MRP_KEY_NONE
} mrp_key_t;

typedef struct {
    /* Directory containing cfunction.ext and mythroad/ (becomes cwd). */
    const char *runtime_dir;
    /* MRP package, relative to runtime_dir (the ext prefixes "mythroad/"). */
    const char *mrp_path;
    /* Entry script inside the package; usually "start.mr". */

    const char *entry;
} mrp_config_t;

typedef enum {
    MRP_TICK_IDLE = 0,
    MRP_TICK_EVENT = 1,
    MRP_TICK_EXIT = 2,
    MRP_TICK_ERROR = -1
} mrp_tick_result;

/* Initialise the VM and start the MRP. The platform's display must already be
 * ready, because startup can draw immediately. Returns 0 on success. */
int mrp_engine_init(const mrp_config_t *cfg);

/* Queue a T9 key event. `pressed` is 1 for press, 0 for release.
 * Must be called from the engine thread. Returns 0 on success. */
int mrp_engine_key(int key, int pressed);

/* Non-zero while queued key events have not been delivered by a tick yet.
 * Libretro-style frame loops use this to drain several key edges per frame. */
int mrp_engine_pending_input(void);

/* Process at most one queued key event or due timer event.
 * Call this in a loop; it is deliberately non-blocking. */
int mrp_engine_tick(void);

/* Milliseconds until the next timer, or UINT32_MAX if no timer is armed. */
uint32_t mrp_engine_next_timeout_ms(void);

int mrp_engine_exit_requested(void);

/* Called by the ext's exit()/mr_exit(). */
void mrp_engine_request_exit(void);

void mrp_engine_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* MRP_ENGINE_H */
