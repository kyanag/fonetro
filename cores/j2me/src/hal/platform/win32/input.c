#include "hal/platform/win32/platform_internal.h"

#include "hal/platform/win32/keys.h"
#include "hal/thread.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool name_equals(const char *left, const char *right)
{
    if (left == NULL || right == NULL) {
        return false;
    }
    while (*left != '\0' && *right != '\0') {
        char a = *left++;
        char b = *right++;
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return *left == '\0' && *right == '\0';
}

bool sm_win32_key_from_name(const char *name, uint32_t *vk)
{
    if (name == NULL || vk == NULL || name[0] == '\0') {
        return false;
    }
    if (name[1] == '\0') {
        char ch = name[0];
        if (ch >= 'a' && ch <= 'z') {
            ch = (char)(ch - 'a' + 'A');
        }
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
            *vk = (uint32_t)ch;
            return true;
        }
    }
    if (name_equals(name, "Up")) { *vk = VK_UP; return true; }
    if (name_equals(name, "Down")) { *vk = VK_DOWN; return true; }
    if (name_equals(name, "Left")) { *vk = VK_LEFT; return true; }
    if (name_equals(name, "Right")) { *vk = VK_RIGHT; return true; }
    if (name_equals(name, "Return") || name_equals(name, "Enter")) {
        *vk = VK_RETURN;
        return true;
    }
    if (name_equals(name, "Space")) { *vk = VK_SPACE; return true; }
    if (name_equals(name, "Tab")) { *vk = VK_TAB; return true; }
    if (name_equals(name, "Backspace")) { *vk = VK_BACK; return true; }
    if (name_equals(name, "Escape") || name_equals(name, "Esc")) {
        *vk = VK_ESCAPE;
        return true;
    }
    if (name_equals(name, "Insert")) { *vk = VK_INSERT; return true; }
    if (name_equals(name, "Delete") || name_equals(name, "Del")) {
        *vk = VK_DELETE;
        return true;
    }
    if (name_equals(name, "Home")) { *vk = VK_HOME; return true; }
    if (name_equals(name, "End")) { *vk = VK_END; return true; }
    if (name_equals(name, "PageUp")) { *vk = VK_PRIOR; return true; }
    if (name_equals(name, "PageDown")) { *vk = VK_NEXT; return true; }
    if (name_equals(name, "Multiply")) { *vk = VK_MULTIPLY; return true; }
    if (name_equals(name, "Add")) { *vk = VK_ADD; return true; }
    if (name_equals(name, "Subtract")) { *vk = VK_SUBTRACT; return true; }
    if (name_equals(name, "Decimal")) { *vk = VK_DECIMAL; return true; }
    if (name_equals(name, "Divide")) { *vk = VK_DIVIDE; return true; }
    if (name_equals(name, "Period") || name_equals(name, "OemPeriod")) {
        *vk = VK_OEM_PERIOD;
        return true;
    }
    if (name_equals(name, "Comma") || name_equals(name, "OemComma")) {
        *vk = VK_OEM_COMMA;
        return true;
    }
    if (name_equals(name, "Semicolon") || name_equals(name, "OemSemicolon")) {
        *vk = VK_OEM_1;
        return true;
    }
    if (name_equals(name, "Slash") || name_equals(name, "OemQuestion")) {
        *vk = VK_OEM_2;
        return true;
    }
    if (name_equals(name, "Backquote") || name_equals(name, "OemTilde")) {
        *vk = VK_OEM_3;
        return true;
    }
    if (name_equals(name, "LeftBracket") || name_equals(name, "OemOpenBracket")) {
        *vk = VK_OEM_4;
        return true;
    }
    if (name_equals(name, "Backslash") || name_equals(name, "OemPipe")) {
        *vk = VK_OEM_5;
        return true;
    }
    if (name_equals(name, "RightBracket") || name_equals(name, "OemCloseBracket")) {
        *vk = VK_OEM_6;
        return true;
    }
    if (name_equals(name, "Apostrophe") || name_equals(name, "OemQuotes")) {
        *vk = VK_OEM_7;
        return true;
    }
    if (name_equals(name, "Minus") || name_equals(name, "OemMinus")) {
        *vk = VK_OEM_MINUS;
        return true;
    }
    if (name_equals(name, "Equals") || name_equals(name, "OemPlus")) {
        *vk = VK_OEM_PLUS;
        return true;
    }
    if (name[0] == 'F' || name[0] == 'f') {
        int number = 0;
        const char *at = name + 1;
        while (*at >= '0' && *at <= '9') {
            number = number * 10 + (*at - '0');
            at++;
        }
        if (*at == '\0' && number >= 1 && number <= 24) {
            *vk = (uint32_t)(VK_F1 + number - 1);
            return true;
        }
    }
    if (name_equals(name, "Numpad0")) { *vk = VK_NUMPAD0; return true; }
    if (name_equals(name, "Numpad1")) { *vk = VK_NUMPAD1; return true; }
    if (name_equals(name, "Numpad2")) { *vk = VK_NUMPAD2; return true; }
    if (name_equals(name, "Numpad3")) { *vk = VK_NUMPAD3; return true; }
    if (name_equals(name, "Numpad4")) { *vk = VK_NUMPAD4; return true; }
    if (name_equals(name, "Numpad5")) { *vk = VK_NUMPAD5; return true; }
    if (name_equals(name, "Numpad6")) { *vk = VK_NUMPAD6; return true; }
    if (name_equals(name, "Numpad7")) { *vk = VK_NUMPAD7; return true; }
    if (name_equals(name, "Numpad8")) { *vk = VK_NUMPAD8; return true; }
    if (name_equals(name, "Numpad9")) { *vk = VK_NUMPAD9; return true; }
    return false;
}

static const char *special_key_name(uint32_t vk)
{
    switch (vk) {
    case VK_UP: return "Up";
    case VK_DOWN: return "Down";
    case VK_LEFT: return "Left";
    case VK_RIGHT: return "Right";
    case VK_RETURN: return "Return";
    case VK_SPACE: return "Space";
    case VK_TAB: return "Tab";
    case VK_BACK: return "Backspace";
    case VK_ESCAPE: return "Escape";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PageUp";
    case VK_NEXT: return "PageDown";
    case VK_MULTIPLY: return "Multiply";
    case VK_ADD: return "Add";
    case VK_SUBTRACT: return "Subtract";
    case VK_DECIMAL: return "Decimal";
    case VK_DIVIDE: return "Divide";
    case VK_OEM_PERIOD: return "Period";
    case VK_OEM_COMMA: return "Comma";
    case VK_OEM_1: return "Semicolon";
    case VK_OEM_2: return "Slash";
    case VK_OEM_3: return "Backquote";
    case VK_OEM_4: return "LeftBracket";
    case VK_OEM_5: return "Backslash";
    case VK_OEM_6: return "RightBracket";
    case VK_OEM_7: return "Apostrophe";
    case VK_OEM_MINUS: return "Minus";
    case VK_OEM_PLUS: return "Equals";
    default: return NULL;
    }
}

bool sm_win32_key_name(uint32_t vk, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return false;
    }
    out[0] = '\0';
    const char *special = special_key_name(vk);
    if (special != NULL) {
        (void)snprintf(out, cap, "%s", special);
        return true;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        (void)snprintf(out, cap, "%c", (int)vk);
        return true;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        (void)snprintf(out, cap, "F%u", (unsigned)(vk - VK_F1 + 1));
        return true;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        (void)snprintf(out, cap, "Numpad%u", (unsigned)(vk - VK_NUMPAD0));
        return true;
    }
    return false;
}

bool sm_win32_key_is_bindable(uint32_t vk)
{
    if (vk == 0 || vk == VK_ESCAPE) {
        return false;
    }
    /* F9/F10 are shell screenshots/theater; F11/F12 are reserved by the
     * windowed host.  None of them may be captured as a game binding. */
    if (vk >= VK_F9 && vk <= VK_F12) {
        return false;
    }
    char name[SM_KEYMAP_KEY_NAME_MAX];
    return sm_win32_key_name(vk, name, sizeof(name));
}

static int32_t map_custom_key(const SmWin32Hal *platform, WPARAM vk)
{
    if (platform == NULL) {
        return 0;
    }
    for (int action = 0; action < SM_KEYMAP_ACTION_COUNT; action++) {
        for (int i = 0; i < platform->keymap.count[action]; i++) {
            if (platform->keymap.vk[action][i] == (uint32_t)vk) {
                return sm_keymap_action_code(action);
            }
        }
    }
    return 0;
}

static int32_t sm_win32_map_key(const SmWin32Hal *platform, WPARAM vk)
{
    int32_t custom = map_custom_key(platform, vk);
    if (custom != 0) {
        return custom;
    }
    if (vk >= '0' && vk <= '9') {
        return (int32_t)vk;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return (int32_t)('0' + (vk - VK_NUMPAD0));
    }
    switch (vk) {
    case VK_UP:
    case 'W':
        return -1;
    case VK_DOWN:
    case 'S':
        return -2;
    case VK_LEFT:
    case 'A':
        return -3;
    case VK_RIGHT:
    case 'D':
        return -4;
    case VK_RETURN:
    case VK_SPACE:
    case 'J':
        return -5;
    case VK_F1:
    case 'K':
        return -6;
    case VK_F2:
    case 'L':
        return -7;
    case 'Z':
        return -6;
    case 'X':
        return -7;
    case 'C':
    case VK_F3:
        return -8;
    case 'V':
    case VK_F4:
        return -9;
    case VK_MULTIPLY:
        return 42;
    case VK_DECIMAL:
    case VK_OEM_PERIOD:
        return 35;
    default:
        return 0;
    }
}

static void sm_win32_input_push(SmWin32Hal *platform, int32_t key,
                                SmKeyAction action)
{
    if (platform == NULL || platform->input_push == NULL) {
        return;
    }
    SmInputEvent event;
    memset(&event, 0, sizeof(event));
    event.key_code = key;
    event.action = action;
    event.source = SM_KEY_SOURCE_HOST;
    event.source_id = 0;
    event.time_ms = (uint32_t)sm_os_now_ms();
    (void)platform->input_push(platform->input_user, &event);
}

static bool win_input_start(void *ctx, SmInputPushFn push, void *user,
                            char *errbuf, size_t errcap)
{
    SmWin32Hal *platform = (SmWin32Hal *)ctx;
    if (platform == NULL || push == NULL) {
        (void)snprintf(errbuf, errcap, "invalid input context");
        return false;
    }
    if (platform->hwnd == NULL) {
        (void)snprintf(errbuf, errcap, "display window is not initialized");
        return false;
    }
    platform->input_push = push;
    platform->input_user = user;
    return true;
}

static void win_input_stop(void *ctx)
{
    SmWin32Hal *platform = (SmWin32Hal *)ctx;
    if (platform != NULL) {
        platform->input_push = NULL;
        platform->input_user = NULL;
    }
}

void sm_win32_input_handle_key(SmWin32Hal *platform, WPARAM vk, bool down)
{
    if (platform == NULL) {
        return;
    }
    int32_t key = sm_win32_map_key(platform, vk);
    if (key != 0) {
        sm_win32_input_push(platform, key,
                            down ? SM_KEY_PRESSED : SM_KEY_RELEASED);
    }
}

void sm_win32_input_set_keymap(SmWin32Hal *platform, const SmKeymap *keymap)
{
    if (platform == NULL) {
        return;
    }
    memset(&platform->keymap, 0, sizeof(platform->keymap));
    if (keymap == NULL) {
        return;
    }
    for (int action = 0; action < SM_KEYMAP_ACTION_COUNT; action++) {
        for (int i = 0; i < keymap->key_count[action] &&
                        i < SM_KEYMAP_KEYS_MAX; i++) {
            uint32_t vk = 0;
            if (sm_win32_key_from_name(keymap->keys[action][i], &vk) &&
                sm_win32_key_is_bindable(vk)) {
                platform->keymap.vk[action][platform->keymap.count[action]++] =
                    vk;
            }
        }
    }
}

void sm_win32_input_init_struct(SmHalInput *input, SmWin32Hal *platform)
{
    input->ctx = platform;
    input->start = win_input_start;
    input->stop = win_input_stop;
}
