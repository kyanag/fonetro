#include "common/keymap.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static FILE *keymap_fopen(const char *path, const char *mode)
{
    wchar_t wide_path[32768];
    wchar_t wide_mode[8];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) <=
            0 ||
        MultiByteToWideChar(CP_UTF8, 0, mode, -1, wide_mode,
                            (int)(sizeof(wide_mode) / sizeof(wide_mode[0]))) <=
            0) {
        return NULL;
    }
    FILE *file = _wfopen(wide_path, wide_mode);
    if (file == NULL &&
        MultiByteToWideChar(CP_ACP, 0, path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) >
            0) {
        file = _wfopen(wide_path, wide_mode);
    }
    return file;
}
#else
static FILE *keymap_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif

typedef struct SmKeymapActionInfo {
    const char *id;
    const char *label;
    int32_t code;
    const char *default_keys;
} SmKeymapActionInfo;

static const SmKeymapActionInfo g_actions[SM_KEYMAP_ACTION_COUNT] = {
    {"up", "Up", -1, "Up,W"},
    {"down", "Down", -2, "Down,S"},
    {"left", "Left", -3, "Left,A"},
    {"right", "Right", -4, "Right,D"},
    {"fire", "Fire", -5, "Return,Space,J"},
    {"soft_left", "Soft Left", -6, "F1,K"},
    {"soft_right", "Soft Right", -7, "F2,L"},
    {"game_a", "Game A", -6, "Z"},
    {"game_b", "Game B", -7, "X"},
    {"game_c", "Game C", -8, "C"},
    {"game_d", "Game D", -9, "V"},
    {"star", "Star", 42, "Multiply"},
    {"pound", "Pound", 35, "Decimal,Period"},
};

int sm_keymap_action_count(void)
{
    return SM_KEYMAP_ACTION_COUNT;
}

const char *sm_keymap_action_id(int action)
{
    return action >= 0 && action < SM_KEYMAP_ACTION_COUNT
               ? g_actions[action].id
               : "";
}

const char *sm_keymap_action_label(int action)
{
    return action >= 0 && action < SM_KEYMAP_ACTION_COUNT
               ? g_actions[action].label
               : "";
}

int32_t sm_keymap_action_code(int action)
{
    return action >= 0 && action < SM_KEYMAP_ACTION_COUNT
               ? g_actions[action].code
               : 0;
}

static void copy_key(char *out, const char *text)
{
    if (out == NULL) {
        return;
    }
    out[0] = '\0';
    if (text == NULL) {
        return;
    }
    size_t length = strlen(text);
    if (length >= SM_KEYMAP_KEY_NAME_MAX) {
        length = SM_KEYMAP_KEY_NAME_MAX - 1;
    }
    memcpy(out, text, length);
    out[length] = '\0';
}

static void parse_keys(SmKeymap *map, int action, const char *text)
{
    map->key_count[action] = 0;
    if (text == NULL) {
        return;
    }
    while (*text != '\0' && map->key_count[action] < SM_KEYMAP_KEYS_MAX) {
        while (*text == ' ' || *text == '\t' || *text == ',') {
            text++;
        }
        if (*text == '\0') {
            break;
        }
        const char *start = text;
        while (*text != '\0' && *text != ',') {
            text++;
        }
        const char *end = text;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
            end--;
        }
        while (start < end && (*start == ' ' || *start == '\t')) {
            start++;
        }
        if (end > start) {
            size_t length = (size_t)(end - start);
            if (length >= SM_KEYMAP_KEY_NAME_MAX) {
                length = SM_KEYMAP_KEY_NAME_MAX - 1;
            }
            memcpy(map->keys[action][map->key_count[action]], start, length);
            map->keys[action][map->key_count[action]][length] = '\0';
            map->key_count[action]++;
        }
    }
}

void sm_keymap_init_default(SmKeymap *map)
{
    if (map == NULL) {
        return;
    }
    memset(map, 0, sizeof(*map));
    for (int action = 0; action < SM_KEYMAP_ACTION_COUNT; action++) {
        parse_keys(map, action, g_actions[action].default_keys);
    }
}

void sm_keymap_reset_action(SmKeymap *map, int action)
{
    if (map == NULL || action < 0 || action >= SM_KEYMAP_ACTION_COUNT) {
        return;
    }
    parse_keys(map, action, g_actions[action].default_keys);
}

bool sm_keymap_action_is_default(const SmKeymap *map, int action)
{
    if (map == NULL || action < 0 || action >= SM_KEYMAP_ACTION_COUNT) {
        return true;
    }
    SmKeymap defaults;
    sm_keymap_init_default(&defaults);
    if (map->key_count[action] != defaults.key_count[action]) {
        return false;
    }
    for (int i = 0; i < map->key_count[action]; i++) {
        if (strcmp(map->keys[action][i], defaults.keys[action][i]) != 0) {
            return false;
        }
    }
    return true;
}

bool sm_keymap_set_key(SmKeymap *map, int action, const char *key_name)
{
    if (map == NULL || action < 0 || action >= SM_KEYMAP_ACTION_COUNT ||
        key_name == NULL || key_name[0] == '\0') {
        return false;
    }
    map->key_count[action] = 0;
    copy_key(map->keys[action][0], key_name);
    map->key_count[action] = 1;
    return true;
}

const char *sm_keymap_key(const SmKeymap *map, int action, int index)
{
    if (map == NULL || action < 0 || action >= SM_KEYMAP_ACTION_COUNT ||
        index < 0 || index >= map->key_count[action]) {
        return NULL;
    }
    return map->keys[action][index];
}

int sm_keymap_key_count(const SmKeymap *map, int action)
{
    if (map == NULL || action < 0 || action >= SM_KEYMAP_ACTION_COUNT) {
        return 0;
    }
    return map->key_count[action];
}

bool sm_keymap_exists(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    FILE *file = keymap_fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    fclose(file);
    return true;
}

bool sm_keymap_load(SmKeymap *map, const char *path, char *errbuf,
                    size_t errcap)
{
    if (map == NULL || path == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "invalid keymap path");
        }
        return false;
    }
    sm_keymap_init_default(map);
    FILE *file = keymap_fopen(path, "rb");
    if (file == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot read %s", path);
        }
        return false;
    }
    char line[512];
    bool ok = true;
    while (fgets(line, sizeof(line), file) != NULL) {
        size_t length = strlen(line);
        while (length > 0 &&
               (line[length - 1] == '\n' || line[length - 1] == '\r' ||
                line[length - 1] == ' ' || line[length - 1] == '\t')) {
            line[--length] = '\0';
        }
        char *text = line;
        while (*text == ' ' || *text == '\t') {
            text++;
        }
        if (*text == '\0' || *text == '#' || *text == ';') {
            continue;
        }
        char *equals = strchr(text, '=');
        if (equals == NULL) {
            ok = false;
            continue;
        }
        *equals = '\0';
        char *id = text;
        char *value = equals + 1;
        while (*value == ' ' || *value == '\t') {
            value++;
        }
        char *end = id + strlen(id);
        while (end > id && (end[-1] == ' ' || end[-1] == '\t')) {
            *--end = '\0';
        }
        int action = -1;
        for (int i = 0; i < SM_KEYMAP_ACTION_COUNT; i++) {
            if (strcmp(id, g_actions[i].id) == 0) {
                action = i;
                break;
            }
        }
        if (action >= 0) {
            parse_keys(map, action, value);
        }
    }
    fclose(file);
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    return ok;
}

bool sm_keymap_save(const SmKeymap *map, const char *path, char *errbuf,
                    size_t errcap)
{
    if (map == NULL || path == NULL || path[0] == '\0') {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "invalid keymap path");
        }
        return false;
    }
    FILE *file = keymap_fopen(path, "wb");
    if (file == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write %s", path);
        }
        return false;
    }
    bool ok = true;
    for (int action = 0; action < SM_KEYMAP_ACTION_COUNT; action++) {
        if (fprintf(file, "%s=", g_actions[action].id) < 0) {
            ok = false;
            break;
        }
        for (int i = 0; i < map->key_count[action]; i++) {
            if (i > 0 && fputc(',', file) == EOF) {
                ok = false;
                break;
            }
            if (fputs(map->keys[action][i], file) == EOF) {
                ok = false;
                break;
            }
        }
        if (!ok || fputc('\n', file) == EOF) {
            ok = false;
            break;
        }
    }
    if (fclose(file) != 0) {
        ok = false;
    }
    if (!ok && errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "cannot write %s", path);
    }
    return ok;
}
