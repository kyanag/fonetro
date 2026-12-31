/*
 * Opt-in allocation trace for MRPs that bundle the "Sky" engine's own
 * cfunction.ext with its Mem-S allocator (g04 DNF / g09 宠物王国白金).
 *
 * Enable with:
 *     set MRP_ALLOC_TRACE=alloc_trace.txt
 *
 * The trace is completely inactive unless the env var is set. While enabled we
 * watch guest log lines: the outer runtime prints "--- ext: @XXXXXXXX" when it
 * maps a cached ext image. We check whether the image at that address contains
 * the "Mem-S: WARNING:no memory,need[%d]" format string. If so we locate the
 * public allocator wrappers and the internal Mem-S alloc/free functions by
 * decoding the PC-relative Thumb code, then install exact-address code hooks.
 * The log records requests, results, caller sites and the Mem-S control block
 * / free-list state, plus a full free-list dump on failure.
 */
#include "./header/alloc_trace.h"

#include <stdlib.h>

#define TRACE_IMG_SIZE 0x8000u
#define TRACE_MAX_WRAPPERS 4

static const char WARN_FMT[] = "Mem-S: WARNING:no memory,need[%d]";

/* Signature of Mem-S free-block insertion: ldr r2,[pc,#imm]; push {r4-r7};
 * add r2,sb; ldr r3,[r2]. Identical in the g04 and g09 builds. */
static const uint8_t FREE_BLK_SIG[8] = {
    0x23, 0x4a, 0xf0, 0xb4, 0x4a, 0x44, 0x13, 0x68,
};

typedef struct {
    int used;
    uint32_t entry_off;    /* wrapper entry (push {..., lr}), 0 if unknown */
    uint32_t alloc_bl_off; /* bl to internal Mem-S malloc */
    uint32_t fallback_bl_off; /* bl to app-heap fallback malloc, 0 if none */
    uint32_t pending_req;
    uint32_t pending_lr;
    uint32_t pending_fb_req;
} trace_wrapper;

static struct {
    int enabled;
    int hooked;
    FILE *fp;

    uint32_t base;      /* guest address of the ext image */
    uint32_t alloc_fn;  /* ext offset of internal Mem-S malloc */
    uint32_t free_fn;   /* ext offset of Mem-S free-block insert, 0 if unknown */
    uint32_t g_off;     /* offset from SB to the global holding the ctrl ptr */
    uint32_t sb_ms;     /* SB value used inside Sky's critical section */

    trace_wrapper wrappers[TRACE_MAX_WRAPPERS];
    int nwrappers;

    uint64_t seq;
    uint64_t n_alloc_ok, n_alloc_fail, n_fallback, n_free;
} g_tr;

static uint8_t g_img_buf[TRACE_IMG_SIZE];

static uint16_t img16(uint32_t off) {
    uint16_t v;
    memcpy(&v, g_img_buf + off, 2);
    return v;
}

static uint32_t img32(uint32_t off) {
    uint32_t v;
    memcpy(&v, g_img_buf + off, 4);
    return v;
}

static uint32_t reg_read(uc_engine *uc, int rid) {
    uint32_t v = 0;
    uc_reg_read(uc, rid, &v);
    return v;
}

static int mem_read32(uc_engine *uc, uint32_t addr, uint32_t *out) {
    return uc_mem_read(uc, addr, out, 4) == 0;
}

/* ------------------------------------------------------------------ code scan */

static int find_warn_string(uint32_t *off_out) {
    for (uint32_t i = 8; i + sizeof(WARN_FMT) <= TRACE_IMG_SIZE; i += 2) {
        if (memcmp(g_img_buf + i, WARN_FMT, sizeof(WARN_FMT)) == 0) {
            *off_out = i;
            return 1;
        }
    }
    return 0;
}

static int thumb_bl_target(uint32_t off, uint32_t *target) {
    if (off + 4 > TRACE_IMG_SIZE) return 0;
    uint16_t h1 = img16(off), h2 = img16(off + 2);
    if ((h1 & 0xF800) != 0xF000 || (h2 & 0xF800) != 0xF800) return 0;
    int32_t S = (h1 >> 10) & 1;
    int32_t imm10 = h1 & 0x3FF;
    int32_t J1 = (h2 >> 13) & 1;
    int32_t J2 = (h2 >> 11) & 1;
    int32_t I1 = 1 - (J1 ^ S);
    int32_t I2 = 1 - (J2 ^ S);
    int32_t imm = (S << 24) | (I1 << 23) | (I2 << 22) | (imm10 << 12) | ((h2 & 0x7FF) << 1);
    if (S) imm -= (1 << 25);
    *target = (uint32_t)((int32_t)off + 4 + imm);
    return 1;
}

/* Find a "ldr rD,[pc,#imm]; ...; add rD,pc" sequence whose computed address is
 * target_off. Returns the offset of the ldr. */
static int refs_to_offset(uint32_t target_off, uint32_t *refs, int max_refs) {
    int n = 0;
    for (uint32_t i = 8; i + 12 <= TRACE_IMG_SIZE; i += 2) {
        uint16_t h = img16(i);
        if ((h & 0xF800) != 0x4800) continue;
        int rd = (h >> 8) & 7;
        uint32_t imm = (uint32_t)(h & 0xFF) * 4;
        uint32_t lit = ((i + 4) & ~3u) + imm;
        if (lit + 4 > TRACE_IMG_SIZE) continue;
        uint32_t v = img32(lit);
        for (int k = 1; k <= 4; k++) {
            uint32_t a2 = i + 2 * k;
            if (a2 + 2 > TRACE_IMG_SIZE) break;
            uint16_t h2 = img16(a2);
            if ((h2 & 0xFF00) != 0x4400) continue;
            int rm = (h2 >> 3) & 0xF;
            int rdn = (h2 & 7) | ((h2 >> 4) & 8);
            if (rm == 15 && rdn == rd) {
                /* Thumb high-register ADD with PC: PC = instr + 4 (bit0 clear). */
                uint32_t tgt = (a2 + 4) + v;
                if (tgt == target_off && n < max_refs) refs[n++] = i;
                break;
            }
        }
    }
    return n;
}

static int blob_contains(const uint8_t *sig, size_t n, uint32_t *off_out) {
    for (uint32_t i = 8; i + n <= TRACE_IMG_SIZE; i += 2) {
        if (memcmp(g_img_buf + i, sig, n) == 0) {
            *off_out = i;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ Mem-S state */

typedef struct {
    int ok;
    uint32_t ctrl;
    uint32_t init_free; /* +0x00 */
    uint32_t top;       /* +0x04 aTop */
    uint32_t base;      /* +0x08 */
    uint32_t left;      /* +0x0c */
    uint32_t end;       /* +0x10 */
    uint32_t init_free2;/* +0x14 */
    uint32_t first;     /* +0x18 first free block offset */
    uint32_t field1c;   /* +0x1c */
} ms_state;

static int read_ms_state(uc_engine *uc, ms_state *s) {
    memset(s, 0, sizeof(*s));
    if (!g_tr.hooked || !g_tr.alloc_fn) return 0;
    uint32_t sb = reg_read(uc, UC_ARM_REG_R9);
    if (g_tr.sb_ms) sb = g_tr.sb_ms;
    uint32_t ctrl = 0;
    if (!mem_read32(uc, sb + g_tr.g_off, &ctrl) || ctrl == 0 || ctrl < 0x80000u) return 0;
    s->ctrl = ctrl;
    if (!mem_read32(uc, ctrl + 0x00, &s->init_free) ||
        !mem_read32(uc, ctrl + 0x04, &s->top) ||
        !mem_read32(uc, ctrl + 0x08, &s->base) ||
        !mem_read32(uc, ctrl + 0x0c, &s->left) ||
        !mem_read32(uc, ctrl + 0x10, &s->end) ||
        !mem_read32(uc, ctrl + 0x14, &s->init_free2) ||
        !mem_read32(uc, ctrl + 0x18, &s->first) ||
        !mem_read32(uc, ctrl + 0x1c, &s->field1c)) {
        return 0;
    }
    /* Basic sanity: base/end inside guest RAM and properly ordered. */
    if (s->base < ctrl || s->end <= s->base || (s->end - s->base) > 16u * 1024 * 1024) return 0;
    s->ok = 1;
    return 1;
}

static void log_state(uc_engine *uc) {
    ms_state s;
    if (!read_ms_state(uc, &s)) {
        fprintf(g_tr.fp, " | state=unreadable");
        return;
    }
    fprintf(g_tr.fp, " | ctrl=%08x left=%u top=%u first=%u base=%08x end=%08x",
            s.ctrl, s.left, s.top, s.first, s.base, s.end);
}

static void log_freelist(uc_engine *uc, const char *tag) {
    ms_state s;
    if (!read_ms_state(uc, &s)) {
        fprintf(g_tr.fp, " | %s: state unreadable\n", tag);
        return;
    }
    uint32_t span = s.end - s.base;
    uint32_t off = s.first;
    uint32_t sum = 0;
    int n = 0, bad = 0;
    fprintf(g_tr.fp, " | %s: free_sum=", tag);
    /* First pass: walk and store for printing. */
    uint32_t blk_off[64], blk_len[64];
    while (off != span && n < 64) {
        uint32_t p = s.base + off;
        if (off > span || p < s.base || p + 8 > s.end) {
            bad = 1;
            fprintf(g_tr.fp, "BAD(off=%u)", off);
            break;
        }
        uint32_t next = 0, len = 0;
        if (!mem_read32(uc, p, &next) || !mem_read32(uc, p + 4, &len)) {
            bad = 1;
            fprintf(g_tr.fp, "UNREADABLE(off=%u)", off);
            break;
        }
        blk_off[n] = off;
        blk_len[n] = len;
        sum += len;
        n++;
        if (next <= off) {
            if (next != span) {
                bad = 1;
                fprintf(g_tr.fp, "BAD_NEXT(off=%u,next=%u)", off, next);
            }
            break;
        }
        off = next;
    }
    fprintf(g_tr.fp, "%u%s left=%u%s blocks=%d [", sum, (sum == s.left) ? "" : "(!=left)", s.left,
            (sum == s.left && !bad) ? "" : " CORRUPT", n);
    for (int i = 0; i < n; i++) {
        fprintf(g_tr.fp, "%s%u:%u", i ? ", " : "", blk_off[i], blk_len[i]);
    }
    fprintf(g_tr.fp, "]%s\n", bad ? " BAD" : "");
}

/* ------------------------------------------------------------------ hooks */

static void hook_wrapper_entry(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size;
    int idx = (int)(uintptr_t)ud;
    trace_wrapper *w = &g_tr.wrappers[idx];
    w->pending_lr = reg_read(uc, UC_ARM_REG_LR);
    w->pending_req = 0;
    w->pending_fb_req = 0;
}

static void hook_alloc_bl(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size;
    int idx = (int)(uintptr_t)ud;
    trace_wrapper *w = &g_tr.wrappers[idx];
    w->pending_req = reg_read(uc, UC_ARM_REG_R0);
    if (!g_tr.sb_ms) g_tr.sb_ms = reg_read(uc, UC_ARM_REG_R9);
}

static void hook_alloc_ret(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size;
    int idx = (int)(uintptr_t)ud;
    trace_wrapper *w = &g_tr.wrappers[idx];
    uint32_t res = reg_read(uc, UC_ARM_REG_R0);
    uint32_t seq = (uint32_t)++g_tr.seq;
    const char *caller;
    char caller_buf[24];
    uint32_t lr = w->pending_lr;
    if (lr >= g_tr.base && lr < g_tr.base + TRACE_IMG_SIZE) {
        snprintf(caller_buf, sizeof(caller_buf), "ext+0x%x", lr - g_tr.base);
        caller = caller_buf;
    } else if (lr == 0) {
        caller = "?";
    } else {
        snprintf(caller_buf, sizeof(caller_buf), "0x%08x", lr & ~1u);
        caller = caller_buf;
    }

    if (res != 0) {
        g_tr.n_alloc_ok++;
        fprintf(g_tr.fp, "#%-5u W%d@+0x%x caller=%s MemS req=%u -> ptr=%08x OK",
                seq, idx, w->entry_off, caller, w->pending_req, res);
        log_state(uc);
        fprintf(g_tr.fp, "\n");
        if ((g_tr.n_alloc_ok & 63u) == 1) {
            log_freelist(uc, "check");
            fflush(g_tr.fp);
        }
    } else {
        g_tr.n_alloc_fail++;
        fprintf(g_tr.fp, "#%-5u W%d@+0x%x caller=%s MemS req=%u -> FAIL",
                seq, idx, w->entry_off, caller, w->pending_req);
        log_state(uc);
        log_freelist(uc, "fail");
        fflush(g_tr.fp);
    }
}

static void hook_fallback_bl(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size;
    int idx = (int)(uintptr_t)ud;
    trace_wrapper *w = &g_tr.wrappers[idx];
    w->pending_fb_req = reg_read(uc, UC_ARM_REG_R0);
}

static void hook_fallback_ret(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size;
    int idx = (int)(uintptr_t)ud;
    trace_wrapper *w = &g_tr.wrappers[idx];
    uint32_t res = reg_read(uc, UC_ARM_REG_R0);
    g_tr.n_fallback++;
    fprintf(g_tr.fp, "       W%d fallback req=%u -> raw=%08x (%s)\n", idx,
            w->pending_fb_req, res, res ? "app-heap OK" : "app-heap FAIL");
}

static void hook_freeblk(uc_engine *uc, uint64_t address, uint32_t size, void *ud) {
    (void)address; (void)size; (void)ud;
    uint32_t ptr = reg_read(uc, UC_ARM_REG_R0);
    uint32_t len = reg_read(uc, UC_ARM_REG_R1);
    if (!g_tr.sb_ms) g_tr.sb_ms = reg_read(uc, UC_ARM_REG_R9);
    g_tr.n_free++;
    fprintf(g_tr.fp, "F%-5u freeblk ptr=%08x len=%u", (uint32_t)g_tr.n_free, ptr, len);
    log_state(uc);
    fprintf(g_tr.fp, "\n");
}

/* ------------------------------------------------------------------ discovery */

static void add_code_hook(uc_engine *uc, uint32_t guest_addr, void *cb, void *ud) {
    uc_hook hh;
    uc_err err = uc_hook_add(uc, &hh, UC_HOOK_CODE, cb, ud,
                             (uint64_t)guest_addr, (uint64_t)guest_addr, 0);
    if (err != UC_ERR_OK) {
        fprintf(stderr, "[alloc_trace] uc_hook_add(%08x) failed: %d\n", guest_addr, (int)err);
    }
}

static int discover_wrappers(uint32_t str_off) {
    uint32_t refs[8];
    int nrefs = refs_to_offset(str_off, refs, (int)countof(refs));
    if (nrefs == 0) return 0;

    uint32_t alloc_fn = 0;
    for (int r = 0; r < nrefs; r++) {
        uint32_t ldr_off = refs[r];
        /* Nearest preceding BL = call into Mem-S malloc. */
        uint32_t bl_off = 0, bl_tgt = 0;
        for (int32_t b = (int32_t)ldr_off - 2; b >= 8 && b >= (int32_t)ldr_off - 0x60; b -= 2) {
            uint32_t t;
            if (thumb_bl_target((uint32_t)b, &t) && t > 8 && t + 8 < TRACE_IMG_SIZE) {
                /* Internal allocator starts with ldr rX,[pc,#imm] (0x48xx). */
                uint16_t th = img16(t);
                if ((th & 0xF800) == 0x4800) {
                    bl_off = (uint32_t)b;
                    bl_tgt = t;
                    break;
                }
            }
        }
        if (!bl_off) continue;
        if (!alloc_fn) alloc_fn = bl_tgt;
        if (bl_tgt != alloc_fn) continue;

        /* Deduplicate wrappers by alloc call site. */
        int dup = 0;
        for (int i = 0; i < g_tr.nwrappers; i++) {
            if (g_tr.wrappers[i].alloc_bl_off == bl_off) dup = 1;
        }
        if (dup || g_tr.nwrappers >= TRACE_MAX_WRAPPERS) continue;

        trace_wrapper *w = &g_tr.wrappers[g_tr.nwrappers];
        memset(w, 0, sizeof(*w));
        w->used = 1;
        w->alloc_bl_off = bl_off;

        /* Wrapper prologue: nearest preceding push {..., lr} (0xB5xx). */
        for (int32_t b = (int32_t)bl_off - 2; b >= 8 && b >= (int32_t)bl_off - 0x80; b -= 2) {
            uint16_t h = img16((uint32_t)b);
            if ((h & 0xFF00) == 0xB500) {
                w->entry_off = (uint32_t)b;
                break;
            }
        }

        /* Fallback BL: first BL after the warning setup (app-heap malloc). */
        for (uint32_t b = ldr_off + 2; b + 4 <= ldr_off + 0x60 && b + 4 <= TRACE_IMG_SIZE; b += 2) {
            uint32_t t;
            if (thumb_bl_target(b, &t) && t > 8 && t + 4 < TRACE_IMG_SIZE && t != alloc_fn) {
                w->fallback_bl_off = b;
                break;
            }
        }
        g_tr.nwrappers++;
    }
    if (!alloc_fn) return 0;
    g_tr.alloc_fn = alloc_fn;

    /* Locate free-block insertion near the allocator using its byte signature. */
    uint32_t sig_off = 0;
    if (blob_contains(FREE_BLK_SIG, sizeof(FREE_BLK_SIG), &sig_off) &&
        sig_off > alloc_fn && sig_off < alloc_fn + 0x200) {
        g_tr.free_fn = sig_off;
    }

    /* Decode the literal in the allocator prologue:
     *   ldr r1,[pc,#imm] ; push ... ; add r1,sb ; ldr r1,[r1]
     * The literal is the offset from SB to the global holding the ctrl ptr. */
    uint16_t h0 = img16(alloc_fn);
    if ((h0 & 0xF800) == 0x4800) {
        uint32_t imm = (uint32_t)(h0 & 0xFF) * 4;
        uint32_t lit = ((alloc_fn + 4) & ~3u) + imm;
        if (lit + 4 <= TRACE_IMG_SIZE) g_tr.g_off = img32(lit);
    }
    return g_tr.nwrappers > 0;
}

static uint32_t g_candidate_base;

static void alloc_trace_probe(uc_engine *uc, uint32_t base, const char *path) {
    if (!uc || !base || g_tr.enabled) return;

    uint32_t str_off = 0;
    if (uc_mem_read(uc, base, g_img_buf, TRACE_IMG_SIZE) != 0) return;
    if (!find_warn_string(&str_off)) return; /* not a Sky Mem-S ext */

    memset(&g_tr, 0, sizeof(g_tr));
    g_tr.base = base;
    if (discover_wrappers(str_off) == 0) {
        fprintf(stderr, "[alloc_trace] Mem-S ext at %08x but wrappers not found\n", base);
        return;
    }
    g_tr.fp = fopen(path, "w");
    if (!g_tr.fp) {
        fprintf(stderr, "[alloc_trace] cannot open '%s'\n", path);
        return;
    }
    g_tr.enabled = 1;
    fprintf(g_tr.fp,
            "# sky Mem-S trace: ext=%08x alloc_fn=+0x%x free_fn=+0x%x g_off=0x%x wrappers=%d\n",
            base, g_tr.alloc_fn, g_tr.free_fn, g_tr.g_off, g_tr.nwrappers);
    for (int i = 0; i < g_tr.nwrappers; i++) {
        trace_wrapper *w = &g_tr.wrappers[i];
        fprintf(g_tr.fp, "#   W%d entry=+0x%x alloc_bl=+0x%x fallback_bl=+0x%x\n",
                i, w->entry_off, w->alloc_bl_off, w->fallback_bl_off);
        void *ud = (void *)(uintptr_t)i;
        if (w->entry_off) add_code_hook(uc, base + w->entry_off, hook_wrapper_entry, ud);
        add_code_hook(uc, base + w->alloc_bl_off, hook_alloc_bl, ud);
        add_code_hook(uc, base + w->alloc_bl_off + 4, hook_alloc_ret, ud);
        if (w->fallback_bl_off) {
            add_code_hook(uc, base + w->fallback_bl_off, hook_fallback_bl, ud);
            add_code_hook(uc, base + w->fallback_bl_off + 4, hook_fallback_ret, ud);
        }
    }
    if (g_tr.free_fn) add_code_hook(uc, base + g_tr.free_fn, hook_freeblk, NULL);
    g_tr.hooked = 1;
    fflush(g_tr.fp);
    fprintf(stderr, "[alloc_trace] tracing Sky Mem-S ext base=%08x -> %s\n", base, path);
}

/* Called for every guest log message while MRP_ALLOC_TRACE is enabled.
 * The outer runtime prints "--- ext: @XXXXXXXX" right after loading a
 * cached ext image; that gives us the image base of the inner cfunction.ext.
 * If the image is not readable yet we retry once at the first "MEM-I" line. */
void alloc_trace_on_log(uc_engine *uc, const char *msg) {
    if (!msg || g_tr.enabled) return;
    const char *path = getenv("MRP_ALLOC_TRACE");
    if (!path || !*path) return;

    if (strncmp(msg, "--- ext: @", 10) == 0) {
        uint32_t base = (uint32_t)strtoul(msg + 10, NULL, 16);
        g_candidate_base = base;
        alloc_trace_probe(uc, base, path);
    } else if (strncmp(msg, "MEM-I", 5) == 0 && g_candidate_base) {
        /* Retry in case the image was copied after the "@ext" log line. */
        alloc_trace_probe(uc, g_candidate_base, path);
        g_candidate_base = 0;
    }
}

void alloc_trace_close(void) {
    if (g_tr.enabled && g_tr.fp) {
        fprintf(g_tr.fp, "# summary: seq=%u alloc_ok=%u alloc_fail=%u fallback=%u frees=%u\n",
                (uint32_t)g_tr.seq, (uint32_t)g_tr.n_alloc_ok, (uint32_t)g_tr.n_alloc_fail,
                (uint32_t)g_tr.n_fallback, (uint32_t)g_tr.n_free);
        fclose(g_tr.fp);
    }
    g_tr.fp = NULL;
    g_tr.enabled = 0;
    g_tr.hooked = 0;
}
