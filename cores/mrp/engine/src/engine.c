#include "mrp_engine.h"
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Opt-in UI API trace (MRP_UI_TRACE=1): edit/dialog/text host calls. */
static int ui_trace_enabled(void) {
    static int state = -1;
    if (state < 0) {
        const char *v = getenv("MRP_UI_TRACE");
        state = (v && *v && *v != '0');
    }
    return state;
}

#include "./header/bridge.h"
#include "./header/memory.h"
#include "./header/network.h"
#include "./header/types.h"
#include "./header/vmrp.h"

/* Implemented in vm/vmrp.c */
uc_engine *initVmrp(void);
int32_t loadCode(void);
int freeVmrp(uc_engine *uc);

#define KEY_QUEUE_SIZE 64

/* The public T9 enum must stay in sync with Mythroad's MR_KEY_* values. */
_Static_assert((int)MRP_KEY_0 == (int)MR_KEY_0, "key enum drift");
_Static_assert((int)MRP_KEY_STAR == (int)MR_KEY_STAR, "key enum drift");
_Static_assert((int)MRP_KEY_UP == (int)MR_KEY_UP, "key enum drift");
_Static_assert((int)MRP_KEY_SELECT == (int)MR_KEY_SELECT, "key enum drift");
_Static_assert((int)MRP_KEY_CAPTURE == (int)MR_KEY_CAPTURE, "key enum drift");
_Static_assert((int)MRP_KEY_NONE == (int)MR_KEY_NONE, "key enum drift");

static uc_engine *g_uc = NULL;
static int g_initialised = 0;
static int g_exit_requested = 0;

static uint16_t g_timer_period = 0;
static uint64_t g_timer_deadline = 0;
static int g_timer_active = 0;

static struct {
    uint8_t key;
    uint8_t down;
} g_key_queue[KEY_QUEUE_SIZE];
static uint32_t g_key_head = 0;
static uint32_t g_key_tail = 0;

/* ------------------------------------------------------------------ host callbacks */

void guiDrawBitmap(uint16_t *bmp, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!bmp || w <= 0 || h <= 0) return;
    pal_present(bmp, (int)x, (int)y, (int)w, (int)h);
}

int32_t timerStart(uint16_t t) {
    g_timer_period = t;
    g_timer_deadline = pal_now_ms() + (t ? t : 1);
    g_timer_active = 1;
    return MR_SUCCESS;
}

int32_t timerStop(void) {
    g_timer_active = 0;
    return MR_SUCCESS;
}

/* ------------------------------------------------------------------ host edit box
 *
 * Mythroad apps request a modal text box through mr_editCreate(); while it is
 * open, host key events edit the text instead of reaching the app.  OK/Cancel
 * are reported through MR_DIALOG_EVENT (MR_DIALOG_KEY_OK / CANCEL) and the app
 * then reads the text with mr_editGetText() and calls mr_editRelease().
 *
 * Headless/scripted shells provide the text through the normal T9 key stream:
 * digits append, CLEAR deletes, SOFTLEFT/SELECT confirms, SOFTRIGHT/POWER
 * cancels.  Platforms with a real screen can render an overlay around this
 * state later without changing the engine protocol.
 */
#define MR_EDIT_ANY 0
#define MR_EDIT_NUMERIC 1
#define MR_EDIT_PASSWORD 2
#define MR_DIALOG_KEY_OK 0
#define MR_DIALOG_KEY_CANCEL 1
#define EDIT_MAX_BYTES 1024

static int g_edit_active = 0;
static int g_edit_type = MR_EDIT_ANY;
static int g_edit_max_chars = 32;
static int g_edit_handle = 0;
static char g_edit_text[EDIT_MAX_BYTES];
static void *g_edit_guest_buf = NULL;
static int g_edit_guest_dirty = 0;

static int utf8_char_count(const char *s, int limit) {
    int chars = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && chars < limit) {
        if ((*p & 0xC0) != 0x80) chars++;
        p++;
    }
    return chars;
}

static int utf8_safe_copy(char *dst, size_t dst_size, const char *src, int max_chars) {
    if (!src || dst_size == 0) {
        if (dst_size) dst[0] = '\0';
        return 0;
    }
    size_t in = 0, out = 0;
    int chars = 0;
    while (in < dst_size - 1 && src[in] != '\0') {
        unsigned char c = (unsigned char)src[in];
        int seq = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : 4;
        if (max_chars > 0 && chars >= max_chars) break;
        if (in + (size_t)seq > dst_size - 1) break;
        for (int i = 0; i < seq; i++) {
            if (src[in + i] == '\0') { seq = i; break; }
            dst[out++] = src[in + i];
        }
        in += (size_t)seq;
        chars++;
    }
    dst[out] = '\0';
    return chars;
}

static void edit_free_guest_buf(void) {
    if (g_edit_guest_buf) {
        my_freeExt(g_edit_guest_buf);
        g_edit_guest_buf = NULL;
    }
    g_edit_guest_dirty = 0;
}

int32_t editCreate(const char *title, const char *text, int32_t type, int32_t max_size) {
    (void)title;
    edit_free_guest_buf();
    g_edit_active = 1;
    g_edit_type = type;
    if (max_size <= 0 || max_size > EDIT_MAX_BYTES) max_size = EDIT_MAX_BYTES;
    g_edit_max_chars = max_size;
    g_edit_text[0] = '\0';
    if (text) utf8_safe_copy(g_edit_text, sizeof(g_edit_text), text, max_size);
    g_edit_handle = 0x1234;
    g_edit_guest_dirty = 1;
    if (ui_trace_enabled()) {
        fprintf(stderr, "[ui] editCreate type=%d max=%d text='%s' -> %d\n",
                type, max_size, g_edit_text, g_edit_handle);
    }
    return g_edit_handle;
}

int32_t editRelease(int32_t edit) {
    if (ui_trace_enabled()) fprintf(stderr, "[ui] editRelease(%d)\n", edit);
    edit_free_guest_buf();
    g_edit_active = 0;
    return MR_SUCCESS;
}

char *editGetText(int32_t edit) {
    if (ui_trace_enabled()) fprintf(stderr, "[ui] editGetText(%d)\n", edit);
    if (!g_edit_guest_dirty && g_edit_guest_buf) return (char *)g_edit_guest_buf;
    edit_free_guest_buf();
    size_t len = strlen(g_edit_text);
    g_edit_guest_buf = my_mallocExt((uint32_t)(len + 1));
    if (!g_edit_guest_buf) return NULL;
    memcpy(g_edit_guest_buf, g_edit_text, len + 1);
    g_edit_guest_dirty = 0;
    return (char *)g_edit_guest_buf;
}

/* Called from mrp_engine_tick for keys while an edit box is open.
 * Return 0 = no dialog event, 1 = OK, -1 = Cancel. */
static int edit_handle_key(int key, int down) {
    if (!down) return 0;
    if (key >= MRP_KEY_0 && key <= MRP_KEY_9) {
        int chars = utf8_char_count(g_edit_text, g_edit_max_chars);
        if (chars < g_edit_max_chars) {
            size_t len = strlen(g_edit_text);
            if (len + 1 < sizeof(g_edit_text)) {
                g_edit_text[len] = (char)('0' + key);
                g_edit_text[len + 1] = '\0';
                g_edit_guest_dirty = 1;
            }
        }
        if (ui_trace_enabled()) fprintf(stderr, "[ui] edit digit '%c' -> '%s'\n", '0' + key, g_edit_text);
        return 0;
    }
    if (key == MRP_KEY_CLEAR) {
        size_t len = strlen(g_edit_text);
        while (len > 0 && ((unsigned char)g_edit_text[len - 1] & 0xC0) == 0x80) len--;
        if (len > 0) len--;
        g_edit_text[len] = '\0';
        g_edit_guest_dirty = 1;
        return 0;
    }
    if (key == MRP_KEY_SOFTLEFT || key == MRP_KEY_SELECT) return 1;
    if (key == MRP_KEY_SOFTRIGHT || key == MRP_KEY_POWER) return -1;
    return 0;
}

void mrp_engine_request_exit(void) {
    g_exit_requested = 1;
}

int mrp_engine_exit_requested(void) {
    return g_exit_requested;
}

/* ------------------------------------------------------------------ public API */

int mrp_engine_init(const mrp_config_t *cfg) {
    pal_log("engine_init: enter");
    if (!cfg || !cfg->runtime_dir || !cfg->mrp_path) {
        pal_log("mrp_engine_init: invalid config");
        return -1;
    }
    if (g_initialised) {
        pal_log("mrp_engine_init: already initialised");
        return -1;
    }
    if (pal_set_cwd(cfg->runtime_dir) != 0) {
        pal_log("mrp_engine_init: cannot chdir to %s", cfg->runtime_dir);
        return -1;
    }
    pal_log("engine_init: cwd set");

    g_uc = initVmrp();
    pal_log("engine_init: initVmrp -> %p", (void *)g_uc);
    if (!g_uc) {
        pal_log("mrp_engine_init: initVmrp failed");
        return -1;
    }
    if (loadCode() != MR_SUCCESS) {
        pal_log("mrp_engine_init: loadCode failed");
        return -1;
    }
    pal_log("engine_init: code loaded");
    bridge_ext_init(g_uc);
    pal_log("engine_init: ext init done");
    if (bridge_dsm_init(g_uc) != MR_SUCCESS) {
        pal_log("mrp_engine_init: bridge_dsm_init failed");
        return -1;
    }
    pal_log("engine_init: dsm init done");

    const char *entry = cfg->entry ? cfg->entry : "start.mr";
    int32_t r = bridge_dsm_mr_start_dsm(g_uc, (char *)cfg->mrp_path, (char *)entry, NULL);
    pal_log("engine_init: start_dsm -> 0x%X", r);
    if (r != MR_SUCCESS) {
        pal_log("mrp_engine_init: start_dsm(%s) -> 0x%X", cfg->mrp_path, r);
        return -1;
    }

    g_initialised = 1;
    pal_log("engine started: %s", cfg->mrp_path);
    return 0;
}

int mrp_engine_key(int key, int pressed) {
    if (!g_initialised) return -1;
    if (key < 0 || key >= MRP_KEY_NONE) return -1;
    uint32_t next = (g_key_head + 1) % KEY_QUEUE_SIZE;
    if (next == g_key_tail) {
        pal_log("key queue full, dropping key %d", key);
        return -1;
    }
    g_key_queue[g_key_head].key = (uint8_t)key;
    g_key_queue[g_key_head].down = pressed ? 1 : 0;
    g_key_head = next;
    return 0;
}

int mrp_engine_pending_input(void) {
    return g_key_head != g_key_tail;
}

int mrp_engine_tick(void) {
    if (!g_initialised) return MRP_TICK_ERROR;
    if (g_exit_requested) return MRP_TICK_EXIT;

    /* Deliver one queued network callback before input/timer events. */
    if (net_poll()) {
        if (g_exit_requested) return MRP_TICK_EXIT;
        return MRP_TICK_EVENT;
    }

    /* Deliver deferred host callbacks (e.g. intercepted SMS billing result). */
    if (bridge_poll_deferred_event(g_uc)) {
        if (g_exit_requested) return MRP_TICK_EXIT;
        return MRP_TICK_EVENT;
    }

    if (g_key_tail != g_key_head) {
        uint8_t key = g_key_queue[g_key_tail].key;
        uint8_t down = g_key_queue[g_key_tail].down;
        g_key_tail = (g_key_tail + 1) % KEY_QUEUE_SIZE;
        if (g_edit_active) {
            int r = edit_handle_key(key, down);
            if (r > 0) {
                event(MR_DIALOG_EVENT, MR_DIALOG_KEY_OK, 0);
            } else if (r < 0) {
                event(MR_DIALOG_EVENT, MR_DIALOG_KEY_CANCEL, 0);
            }
            if (g_exit_requested) return MRP_TICK_EXIT;
            return MRP_TICK_EVENT;
        }
        event(down ? MR_KEY_PRESS : MR_KEY_RELEASE, key, 0);
        if (g_exit_requested) return MRP_TICK_EXIT;
        return MRP_TICK_EVENT;
    }

    if (g_timer_active) {
        uint64_t now = pal_now_ms();
        if (now >= g_timer_deadline) {
            g_timer_active = 0; /* the ext re-arms via timerStart() if it wants */
            timer();
            if (g_exit_requested) return MRP_TICK_EXIT;
            return MRP_TICK_EVENT;
        }
    }
    return MRP_TICK_IDLE;
}

uint32_t mrp_engine_next_timeout_ms(void) {
    if (!g_initialised) return UINT32_MAX;

    uint32_t timeout = UINT32_MAX;
    if (g_timer_active) {
        uint64_t now = pal_now_ms();
        if (now >= g_timer_deadline) {
            timeout = 0;
        } else {
            uint64_t d = g_timer_deadline - now;
            timeout = d > UINT32_MAX ? UINT32_MAX : (uint32_t)d;
        }
    }

    uint32_t net_timeout = net_next_timeout_ms();
    if (net_timeout < timeout) timeout = net_timeout;
    return timeout;
}

void mrp_engine_shutdown(void) {
    net_shutdown();
    if (g_uc) {
        edit_free_guest_buf();
        g_edit_active = 0;
        freeVmrp(g_uc);
        g_uc = NULL;
    }
    g_initialised = 0;
}
