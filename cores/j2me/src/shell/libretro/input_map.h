#ifndef J2ME_SHELL_LIBRETRO_INPUT_MAP_H
#define J2ME_SHELL_LIBRETRO_INPUT_MAP_H

#include <stdbool.h>
#include <stdint.h>

struct SmEngine;

typedef int16_t (*SmLrInputStateFn)(unsigned port, unsigned device,
                                    unsigned index, unsigned id);
typedef void (*SmLrInputTraceFn)(void *user, int32_t key, bool down,
                                 bool keyboard);

typedef enum SmLibretroDpadMode {
    SM_LR_DPAD_ARROWS = 0,
    SM_LR_DPAD_NUMBERS = 1,
    SM_LR_DPAD_BOTH = 2
} SmLibretroDpadMode;

typedef enum SmLibretroSoftkeyMode {
    SM_LR_SOFTKEYS_XY = 0, /* X/Y = soft left/right; L/R = '*'/'#' */
    SM_LR_SOFTKEYS_LR = 1  /* L/R = soft left/right; X/Y = '*'/'#' */
} SmLibretroSoftkeyMode;

#define SM_LR_KEY_COUNT 64

typedef struct SmLibretroInput {
    uint16_t pad_previous;
    int32_t key_codes[SM_LR_KEY_COUNT];
    uint16_t key_previous[SM_LR_KEY_COUNT];
    int key_count;
    int dpad_mode;
    int softkey_mode;
} SmLibretroInput;

void sm_lr_input_init(SmLibretroInput *input, int dpad_mode, bool keyboard,
                      int softkey_mode);

/* Optional diagnostic hook: called after a key event is pushed. */
void sm_lr_input_set_trace(SmLrInputTraceFn fn, void *user);

/* Polls the joypad and keyboard once per retro_run(), emitting only state
 * changes into the engine input hub.  Must run before sm_engine_step(). */
void sm_lr_input_frame(SmLibretroInput *input, SmLrInputStateFn state,
                       struct SmEngine *engine);

#endif
