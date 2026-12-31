#ifndef J2ME_COMMON_KEYMAP_H
#define J2ME_COMMON_KEYMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Per-game keymap file used by the Win32 launcher and input adapter.
 *
 * The file is deliberately a small line format (config/<gameHash>/input.ini):
 *
 *   up=Up,W
 *   fire=Return,Space
 *
 * Each action stores physical key names, not MIDP key codes.  The platform
 * input adapter resolves the names to its own scan codes; the VM still only
 * sees the final MIDP keyCode.  Missing actions fall back to the defaults. */

#define SM_KEYMAP_ACTION_COUNT 13
#define SM_KEYMAP_KEYS_MAX 4
#define SM_KEYMAP_KEY_NAME_MAX 24

typedef enum SmKeymapAction {
    SM_KEYMAP_UP = 0,
    SM_KEYMAP_DOWN,
    SM_KEYMAP_LEFT,
    SM_KEYMAP_RIGHT,
    SM_KEYMAP_FIRE,
    SM_KEYMAP_SOFT_LEFT,
    SM_KEYMAP_SOFT_RIGHT,
    SM_KEYMAP_GAME_A,
    SM_KEYMAP_GAME_B,
    SM_KEYMAP_GAME_C,
    SM_KEYMAP_GAME_D,
    SM_KEYMAP_STAR,
    SM_KEYMAP_POUND
} SmKeymapAction;

typedef struct SmKeymap {
    uint8_t key_count[SM_KEYMAP_ACTION_COUNT];
    char keys[SM_KEYMAP_ACTION_COUNT][SM_KEYMAP_KEYS_MAX]
             [SM_KEYMAP_KEY_NAME_MAX];
} SmKeymap;

int sm_keymap_action_count(void);
const char *sm_keymap_action_id(int action);
const char *sm_keymap_action_label(int action);
int32_t sm_keymap_action_code(int action);

void sm_keymap_init_default(SmKeymap *map);
void sm_keymap_reset_action(SmKeymap *map, int action);
bool sm_keymap_set_key(SmKeymap *map, int action, const char *key_name);
const char *sm_keymap_key(const SmKeymap *map, int action, int index);
int sm_keymap_key_count(const SmKeymap *map, int action);
bool sm_keymap_action_is_default(const SmKeymap *map, int action);

/* Returns false when the file cannot be opened or is malformed.  In both
 * cases the map is left as a valid default map. */
bool sm_keymap_load(SmKeymap *map, const char *path, char *errbuf,
                    size_t errcap);
bool sm_keymap_save(const SmKeymap *map, const char *path, char *errbuf,
                    size_t errcap);
bool sm_keymap_exists(const char *path);

#endif
