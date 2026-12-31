#include "shell/libretro/input_map.h"

#include "engine/engine.h"
#include "hal/thread.h"
#include "libretro.h"

#include <stdbool.h>
#include <string.h>

typedef struct SmLrKeyboardKey {
    unsigned retro_key;
    int32_t midp_key;
} SmLrKeyboardKey;

static SmLrInputTraceFn g_trace;
static void *g_trace_user;

void sm_lr_input_set_trace(SmLrInputTraceFn fn, void *user)
{
    g_trace = fn;
    g_trace_user = user;
}

/* Mirrors docs/keymap.md.  The frontend keyboard device reports RETROK_*
 * values; the engine only ever sees the final MIDP keyCode. */
static const SmLrKeyboardKey kKeyboardKeys[] = {
    {RETROK_UP, -1},
    {RETROK_DOWN, -2},
    {RETROK_LEFT, -3},
    {RETROK_RIGHT, -4},
    {RETROK_w, -1},
    {RETROK_s, -2},
    {RETROK_a, -3},
    {RETROK_d, -4},
    {RETROK_RETURN, -5},
    {RETROK_KP_ENTER, -5},
    {RETROK_SPACE, -5},
    {RETROK_j, -5},
    {RETROK_F1, -6},
    {RETROK_k, -6},
    {RETROK_z, -6},
    {RETROK_F2, -7},
    {RETROK_l, -7},
    {RETROK_x, -7},
    {RETROK_c, -8},
    {RETROK_v, -9},
    {RETROK_0, '0'},
    {RETROK_1, '1'},
    {RETROK_2, '2'},
    {RETROK_3, '3'},
    {RETROK_4, '4'},
    {RETROK_5, '5'},
    {RETROK_6, '6'},
    {RETROK_7, '7'},
    {RETROK_8, '8'},
    {RETROK_9, '9'},
    {RETROK_KP0, '0'},
    {RETROK_KP1, '1'},
    {RETROK_KP2, '2'},
    {RETROK_KP3, '3'},
    {RETROK_KP4, '4'},
    {RETROK_KP5, '5'},
    {RETROK_KP6, '6'},
    {RETROK_KP7, '7'},
    {RETROK_KP8, '8'},
    {RETROK_KP9, '9'},
    {RETROK_ASTERISK, 42},
    {RETROK_KP_MULTIPLY, 42},
    {RETROK_HASH, 35},
    {RETROK_PERIOD, 35},
    {RETROK_KP_PERIOD, 35},
};

static const unsigned kPadButtons[] = {
    RETRO_DEVICE_ID_JOYPAD_UP,    RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_LEFT,  RETRO_DEVICE_ID_JOYPAD_RIGHT,
    RETRO_DEVICE_ID_JOYPAD_A,     RETRO_DEVICE_ID_JOYPAD_B,
    RETRO_DEVICE_ID_JOYPAD_X,     RETRO_DEVICE_ID_JOYPAD_Y,
    RETRO_DEVICE_ID_JOYPAD_L,     RETRO_DEVICE_ID_JOYPAD_R,
    RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT,
};

static void push_key(SmEngine *engine, int32_t key, bool down, bool keyboard)
{
    if (engine == NULL || key == 0) {
        return;
    }
    SmInputEvent event;
    memset(&event, 0, sizeof(event));
    event.key_code = key;
    event.action = down ? SM_KEY_PRESSED : SM_KEY_RELEASED;
    event.source = SM_KEY_SOURCE_HOST;
    event.source_id = 0;
    event.time_ms = (uint32_t)sm_os_now_ms();
    (void)sm_engine_input_push(engine, &event);
    if (g_trace != NULL) {
        g_trace(g_trace_user, key, down, keyboard);
    }
}

static int direction_codes(unsigned id, int mode, int32_t out[2])
{
    int32_t arrow = 0;
    int32_t number = 0;
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_UP:
        arrow = -1;
        number = '2';
        break;
    case RETRO_DEVICE_ID_JOYPAD_DOWN:
        arrow = -2;
        number = '8';
        break;
    case RETRO_DEVICE_ID_JOYPAD_LEFT:
        arrow = -3;
        number = '4';
        break;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT:
        arrow = -4;
        number = '6';
        break;
    default:
        return 0;
    }
    if (mode == SM_LR_DPAD_NUMBERS) {
        out[0] = number;
        return 1;
    }
    out[0] = arrow;
    if (mode == SM_LR_DPAD_BOTH) {
        out[1] = number;
        return 2;
    }
    return 1;
}

static int pad_codes(unsigned id, int mode, int softkey_mode, int32_t out[2])
{
    int direction = direction_codes(id, mode, out);
    if (direction > 0) {
        return direction;
    }
    const bool softkeys_on_lr = softkey_mode == SM_LR_SOFTKEYS_LR;
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_A:
        out[0] = -5; /* Fire */
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_B:
        out[0] = '5'; /* common J2ME confirm */
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_X:
        out[0] = softkeys_on_lr ? 42 : -6;
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_Y:
        out[0] = softkeys_on_lr ? 35 : -7;
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_L:
        out[0] = softkeys_on_lr ? -6 : 42;
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_R:
        out[0] = softkeys_on_lr ? -7 : 35;
        return 1;
    case RETRO_DEVICE_ID_JOYPAD_START:
        out[0] = -5;
        return 1;
    default:
        return 0;
    }
}

void sm_lr_input_init(SmLibretroInput *input, int dpad_mode, bool keyboard,
                      int softkey_mode)
{
    if (input == NULL) {
        return;
    }
    memset(input, 0, sizeof(*input));
    if (dpad_mode < SM_LR_DPAD_ARROWS || dpad_mode > SM_LR_DPAD_BOTH) {
        dpad_mode = SM_LR_DPAD_ARROWS;
    }
    input->dpad_mode = dpad_mode;
    if (softkey_mode < SM_LR_SOFTKEYS_XY ||
        softkey_mode > SM_LR_SOFTKEYS_LR) {
        softkey_mode = SM_LR_SOFTKEYS_XY;
    }
    input->softkey_mode = softkey_mode;
    if (!keyboard) {
        return;
    }
    int count = (int)(sizeof(kKeyboardKeys) / sizeof(kKeyboardKeys[0]));
    if (count > SM_LR_KEY_COUNT) {
        count = SM_LR_KEY_COUNT;
    }
    input->key_count = count;
    for (int i = 0; i < count; i++) {
        input->key_codes[i] = kKeyboardKeys[i].midp_key;
    }
}

void sm_lr_input_frame(SmLibretroInput *input, SmLrInputStateFn state,
                       SmEngine *engine)
{
    if (input == NULL || state == NULL || engine == NULL) {
        return;
    }

    uint16_t pad = 0;
    const int button_count =
        (int)(sizeof(kPadButtons) / sizeof(kPadButtons[0]));
    for (int i = 0; i < button_count; i++) {
        unsigned id = kPadButtons[i];
        if (state(0, RETRO_DEVICE_JOYPAD, 0, id) != 0) {
            pad |= (uint16_t)(1u << id);
        }
    }

    uint16_t changed = (uint16_t)(pad ^ input->pad_previous);
    if (changed != 0) {
        for (int i = 0; i < button_count; i++) {
            unsigned id = kPadButtons[i];
            uint16_t bit = (uint16_t)(1u << id);
            if ((changed & bit) == 0) {
                continue;
            }
            int32_t codes[2] = {0, 0};
            int code_count =
                pad_codes(id, input->dpad_mode, input->softkey_mode, codes);
            bool down = (pad & bit) != 0;
            for (int c = 0; c < code_count; c++) {
                push_key(engine, codes[c], down, false);
            }
        }
    }
    input->pad_previous = pad;

    for (int i = 0; i < input->key_count; i++) {
        bool down =
            state(0, RETRO_DEVICE_KEYBOARD, 0, kKeyboardKeys[i].retro_key) != 0;
        uint16_t previous = input->key_previous[i];
        if ((uint16_t)down != previous) {
            push_key(engine, input->key_codes[i], down, true);
            input->key_previous[i] = (uint16_t)down;
        }
    }
}
