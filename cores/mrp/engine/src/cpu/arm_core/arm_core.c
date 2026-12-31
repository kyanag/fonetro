/*
 * arm_core.c - portable ARMv5TE + Thumb-1 interpreter.
 *
 * This is intentionally a small, dependency-free interpreter: it implements
 * exactly the Unicorn API surface used by the vmrp host layer.  Correctness is
 * preferred over speed for the first version; the memcpy loop accelerator
 * below handles the one hot spot measured in M0.
 */

#include "arm_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ARM_CORE_STATS
static uint64_t g_arm_instructions;
static int g_arm_stats_registered;

static void arm_stats_dump(void) {
    fprintf(stderr, "[armcore] instructions=%llu\n",
            (unsigned long long)g_arm_instructions);
    fflush(stderr);
}
#endif

/* ------------------------------------------------------------------ CPSR */

#define CPSR_N 0x80000000u
#define CPSR_Z 0x40000000u
#define CPSR_C 0x20000000u
#define CPSR_V 0x10000000u
#define CPSR_Q 0x08000000u
#define CPSR_T 0x00000020u
#define CPSR_MODE_USER 0x00000010u

#define REG_SP 13
#define REG_LR 14
#define REG_PC 15

#define MAX_REGIONS 4
#define MAX_HOOKS 16

typedef struct uc_region {
    uint32_t base;
    uint32_t size;
    uint8_t *ptr;
    int owned;
} uc_region;

typedef struct uc_hook_entry {
    int type;
    uint64_t begin;
    uint64_t end;
    void *callback;
    void *user_data;
} uc_hook_entry;

struct uc_struct {
    uint32_t r[16];
    uint32_t cpsr;
    uint32_t spsr;

    uc_region regions[MAX_REGIONS];
    int region_count;

    uc_hook_entry hooks[MAX_HOOKS];
    int hook_count;

    int stopped;
    uc_err error;
    uint32_t fault_addr;
    int fault_size;
    uc_mem_type fault_type;

    uint64_t instruction_count;
};

/* ------------------------------------------------------------------ memory */

static uc_region *region_of(uc_engine *uc, uint32_t addr) {
    for (int i = 0; i < uc->region_count; i++) {
        uc_region *r = &uc->regions[i];
        if (addr >= r->base && addr - r->base < r->size) {
            return r;
        }
    }
    return NULL;
}

static int mem_read_raw(uc_engine *uc, uint32_t addr, void *dst, size_t len) {
    uint8_t *out = (uint8_t *)dst;
    size_t done = 0;
    while (done < len) {
        uc_region *r = region_of(uc, addr + (uint32_t)done);
        if (!r) return -1;
        size_t off = (size_t)(addr + (uint32_t)done - r->base);
        size_t chunk = r->size - off;
        if (chunk > len - done) chunk = len - done;
        memcpy(out + done, r->ptr + off, chunk);
        done += chunk;
    }
    return 0;
}

static int mem_write_raw(uc_engine *uc, uint32_t addr, const void *src,
                         size_t len) {
    const uint8_t *in = (const uint8_t *)src;
    size_t done = 0;
    while (done < len) {
        uc_region *r = region_of(uc, addr + (uint32_t)done);
        if (!r) return -1;
        size_t off = (size_t)(addr + (uint32_t)done - r->base);
        size_t chunk = r->size - off;
        if (chunk > len - done) chunk = len - done;
        memcpy(r->ptr + off, in + done, chunk);
        done += chunk;
    }
    return 0;
}

static int mem_fault(uc_engine *uc, uc_mem_type type, uint32_t addr, int size) {
    uc->fault_type = type;
    uc->fault_addr = addr;
    uc->fault_size = size;
    uc->stopped = 1;
    switch (type) {
    case UC_MEM_READ_UNMAPPED:
    case UC_MEM_READ_PROT:
        uc->error = (type == UC_MEM_READ_PROT) ? UC_ERR_READ_PROT
                                               : UC_ERR_READ_UNMAPPED;
        break;
    case UC_MEM_WRITE_UNMAPPED:
    case UC_MEM_WRITE_PROT:
        uc->error = (type == UC_MEM_WRITE_PROT) ? UC_ERR_WRITE_PROT
                                                : UC_ERR_WRITE_UNMAPPED;
        break;
    default:
        uc->error = (type == UC_MEM_FETCH_PROT) ? UC_ERR_FETCH_PROT
                                                : UC_ERR_FETCH_UNMAPPED;
        break;
    }

    for (int i = 0; i < uc->hook_count; i++) {
        uc_hook_entry *h = &uc->hooks[i];
        if ((h->type & UC_HOOK_MEM_INVALID) == 0) continue;
        uc_cb_hookmem_t cb = (uc_cb_hookmem_t)h->callback;
        if (!cb) continue;
        if (!cb(uc, type, addr, size, 0, h->user_data)) {
            uc->stopped = 1;
        }
    }
    return -1;
}

/* Little-endian guest loads.  A fault leaves uc->error set and returns 0. */
static uint8_t ld8(uc_engine *uc, uint32_t addr) {
    uc_region *r = region_of(uc, addr);
    if (!r) {
        mem_fault(uc, UC_MEM_READ_UNMAPPED, addr, 1);
        return 0;
    }
    return r->ptr[addr - r->base];
}

static uint16_t ld16(uc_engine *uc, uint32_t addr) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 2 > r->size) {
        mem_fault(uc, UC_MEM_READ_UNMAPPED, addr, 2);
        return 0;
    }
    uint16_t v;
    memcpy(&v, r->ptr + (addr - r->base), 2);
    return v;
}

static uint32_t ld32(uc_engine *uc, uint32_t addr) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 4 > r->size) {
        mem_fault(uc, UC_MEM_READ_UNMAPPED, addr, 4);
        return 0;
    }
    uint32_t v;
    memcpy(&v, r->ptr + (addr - r->base), 4);
    return v;
}

static void watch_write(uc_engine *uc, uint32_t addr, uint32_t v, int size) {
#ifdef ARM_CORE_DEBUG
    static FILE *wf = NULL;
    static int init = 0;
    if (!init) {
        init = 1;
        const char *p = getenv("ARM_CORE_WATCH");
        if (p) wf = fopen(p, "w");
    }
    if (wf && ((addr >= 0x280000u && addr < 0x282ac0u) ||
               (addr >= 0x27f000u && addr < 0x280000u) ||
               (addr >= 0x282ac0u && addr < 0x282b00u) ||
               (addr >= 0x282b00u && addr < 0x282c00u) ||
               (addr >= 0x2adc00u && addr < 0x2b0b00u))) {
        fprintf(wf, "pc=%08x addr=%08x val=%08x size=%d\n",
                uc->r[REG_PC], addr, v, size);
    }
#else
    (void)uc; (void)addr; (void)v; (void)size;
#endif
}

static void st8(uc_engine *uc, uint32_t addr, uint8_t v) {
    uc_region *r = region_of(uc, addr);
    if (!r) {
        mem_fault(uc, UC_MEM_WRITE_UNMAPPED, addr, 1);
        return;
    }
    watch_write(uc, addr, v, 1);
    r->ptr[addr - r->base] = v;
}

static void st16(uc_engine *uc, uint32_t addr, uint16_t v) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 2 > r->size) {
        mem_fault(uc, UC_MEM_WRITE_UNMAPPED, addr, 2);
        return;
    }
    watch_write(uc, addr, v, 2);
    memcpy(r->ptr + (addr - r->base), &v, 2);
}

static void st32(uc_engine *uc, uint32_t addr, uint32_t v) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 4 > r->size) {
        mem_fault(uc, UC_MEM_WRITE_UNMAPPED, addr, 4);
        return;
    }
    watch_write(uc, addr, v, 4);
    memcpy(r->ptr + (addr - r->base), &v, 4);
}

static uint32_t ld16_fetch(uc_engine *uc, uint32_t addr) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 2 > r->size) {
        mem_fault(uc, UC_MEM_FETCH_UNMAPPED, addr, 2);
        return 0;
    }
    uint16_t v;
    memcpy(&v, r->ptr + (addr - r->base), 2);
    return v;
}

static uint32_t ld32_fetch(uc_engine *uc, uint32_t addr) {
    uc_region *r = region_of(uc, addr);
    if (!r || addr - r->base + 4 > r->size) {
        mem_fault(uc, UC_MEM_FETCH_UNMAPPED, addr, 4);
        return 0;
    }
    uint32_t v;
    memcpy(&v, r->ptr + (addr - r->base), 4);
    return v;
}

/* ------------------------------------------------------------------ flags */

static inline int get_n(uc_engine *uc) { return (uc->cpsr & CPSR_N) != 0; }
static inline int get_z(uc_engine *uc) { return (uc->cpsr & CPSR_Z) != 0; }
static inline int get_c(uc_engine *uc) { return (uc->cpsr & CPSR_C) != 0; }
static inline int get_v(uc_engine *uc) { return (uc->cpsr & CPSR_V) != 0; }
static inline int get_t(uc_engine *uc) { return (uc->cpsr & CPSR_T) != 0; }

static inline void set_nz(uc_engine *uc, uint32_t v) {
    uc->cpsr = (uc->cpsr & ~(CPSR_N | CPSR_Z)) | (v & CPSR_N);
    if (v == 0) uc->cpsr |= CPSR_Z;
}

static inline void set_c(uc_engine *uc, int c) {
    uc->cpsr = (uc->cpsr & ~CPSR_C) | (c ? CPSR_C : 0);
}

static inline void set_v(uc_engine *uc, int v) {
    uc->cpsr = (uc->cpsr & ~CPSR_V) | (v ? CPSR_V : 0);
}

static inline uint32_t add_flags(uc_engine *uc, uint32_t a, uint32_t b,
                                 uint32_t cin, int set) {
    uint64_t u = (uint64_t)a + b + cin;
    uint32_t res = (uint32_t)u;
    if (set) {
        set_nz(uc, res);
        set_c(uc, (u >> 32) != 0);
        set_v(uc, (int)(((~(a ^ b) & (a ^ res)) >> 31) & 1));
    }
    return res;
}

static inline uint32_t sub_flags(uc_engine *uc, uint32_t a, uint32_t b,
                                 uint32_t borrow, int set) {
    uint64_t u = (uint64_t)a - b - borrow;
    uint32_t res = (uint32_t)u;
    if (set) {
        set_nz(uc, res);
        set_c(uc, (uint64_t)a >= ((uint64_t)b + borrow));
        set_v(uc, (int)(((a ^ b) & (a ^ res)) >> 31) & 1);
    }
    return res;
}

static int cond_ok(uc_engine *uc, unsigned cond) {
    switch (cond) {
    case 0: return get_z(uc);
    case 1: return !get_z(uc);
    case 2: return get_c(uc);
    case 3: return !get_c(uc);
    case 4: return get_n(uc);
    case 5: return !get_n(uc);
    case 6: return get_v(uc);
    case 7: return !get_v(uc);
    case 8: return get_c(uc) && !get_z(uc);
    case 9: return !get_c(uc) || get_z(uc);
    case 10: return get_n(uc) == get_v(uc);
    case 11: return get_n(uc) != get_v(uc);
    case 12: return !get_z(uc) && get_n(uc) == get_v(uc);
    case 13: return get_z(uc) || get_n(uc) != get_v(uc);
    case 14: return 1;
    default: return 0;
    }
}

/* ------------------------------------------------------------------ shifts */

static inline uint32_t ror32(uint32_t v, unsigned n) {
    n &= 31;
    if (n == 0) return v;
    return (v >> n) | (v << (32 - n));
}

static uint32_t shift_lsl(uc_engine *uc, uint32_t v, uint32_t n, int *carry,
                          int *valid) {
    if (n == 0) {
        *valid = 0;
        return v;
    }
    *valid = 1;
    if (n < 32) {
        *carry = (int)((v >> (32 - n)) & 1);
        return v << n;
    }
    if (n == 32) {
        *carry = (int)(v & 1);
        return 0;
    }
    *carry = 0;
    return 0;
}

static uint32_t shift_lsr(uc_engine *uc, uint32_t v, uint32_t n, int *carry,
                          int *valid) {
    (void)uc;
    *valid = 1;
    if (n == 0) n = 32; /* encoded #32 */
    if (n < 32) {
        *carry = (int)((v >> (n - 1)) & 1);
        return v >> n;
    }
    if (n == 32) {
        *carry = (int)((v >> 31) & 1);
        return 0;
    }
    *carry = 0;
    return 0;
}

static uint32_t shift_asr(uc_engine *uc, uint32_t v, uint32_t n, int *carry,
                          int *valid) {
    (void)uc;
    *valid = 1;
    if (n == 0) n = 32;
    if (n < 32) {
        *carry = (int)((v >> (n - 1)) & 1);
        return (uint32_t)((int32_t)v >> n);
    }
    if (n == 32) {
        *carry = (int)((v >> 31) & 1);
        return (uint32_t)((int32_t)v >> 31);
    }
    *carry = (int)((v >> 31) & 1);
    return (v & 0x80000000u) ? 0xFFFFFFFFu : 0;
}

static uint32_t shift_ror(uc_engine *uc, uint32_t v, uint32_t n, int *carry,
                          int *valid) {
    *valid = 1;
    if (n == 0) {
        /* RRX: 33-bit rotate through carry. */
        *carry = (int)(v & 1);
        return (get_c(uc) ? 0x80000000u : 0) | (v >> 1);
    }
    n &= 31;
    if (n == 0) {
        *carry = (int)((v >> 31) & 1);
        return v;
    }
    *carry = (int)((v >> (n - 1)) & 1);
    return (v >> n) | (v << (32 - n));
}

static uint32_t shift_imm(uc_engine *uc, unsigned type, uint32_t v,
                          uint32_t amount, int *carry, int *valid) {
    switch (type) {
    case 0: return shift_lsl(uc, v, amount, carry, valid);
    case 1: return shift_lsr(uc, v, amount, carry, valid);
    case 2: return shift_asr(uc, v, amount, carry, valid);
    default: return shift_ror(uc, v, amount, carry, valid);
    }
}

static uint32_t shift_reg_amount(uc_engine *uc, unsigned type, uint32_t v,
                                 uint32_t amount, int *carry, int *valid) {
    if ((amount & 0xFF) == 0) {
        *valid = 0; /* register-specified shift by zero: C unchanged */
        return v;
    }
    return shift_imm(uc, type, v, amount & 0xFF, carry, valid);
}

/* ------------------------------------------------------------------ register access */

static uint32_t reg_read(uc_engine *uc, unsigned r, uint32_t pc) {
    if (r == REG_PC) return pc + 8;
    return uc->r[r];
}

/* ------------------------------------------------------------------ ARM operand 2 */

static uint32_t arm_operand2(uc_engine *uc, uint32_t insn, uint32_t pc,
                             int *carry, int *carry_valid) {
    *carry_valid = 0;
    if (insn & (1u << 25)) {
        uint32_t imm = insn & 0xFF;
        unsigned rot = ((insn >> 8) & 0xF) * 2;
        uint32_t v = ror32(imm, rot);
        if (rot != 0) {
            *carry = (int)((v >> 31) & 1);
            *carry_valid = 1;
        }
        return v;
    }

    unsigned rm = insn & 0xF;
    uint32_t v = reg_read(uc, rm, pc);
    unsigned type = (insn >> 5) & 3;

    if (insn & (1u << 4)) {
        unsigned rs = (insn >> 8) & 0xF;
        uint32_t amount = reg_read(uc, rs, pc) & 0xFF;
        int c = 0, valid = 0;
        if (amount == 0) {
            return v; /* register shift by zero leaves C unchanged */
        }
        v = shift_imm(uc, type, v, amount, &c, &valid);
        *carry = c;
        *carry_valid = valid;
        return v;
    }

    uint32_t amount = (insn >> 7) & 0x1F;
    int c = 0, valid = 0;
    v = shift_imm(uc, type, v, amount, &c, &valid);
    *carry = c;
    *carry_valid = valid;
    return v;
}

/* ------------------------------------------------------------------ ARM memory helpers */

static uint32_t arm_ldr_word(uc_engine *uc, uint32_t addr) {
    /*
     * Match Unicorn's default (ARMv7-style) unaligned access: the four bytes
     * starting at addr are read little-endian.  Mythroad's MRP loader relies
     * on this when it reads the 32-bit gzip ISIZE from the end of a
     * non-4-byte-aligned compressed file.  ARMv5's rotate-on-unaligned
     * behaviour gives 0x10979A4A instead of 0x9A4A for such a load.
     */
    return ld32(uc, addr);
}

static void arm_str_word(uc_engine *uc, uint32_t addr, uint32_t v) {
    st32(uc, addr, v);
}

/* ------------------------------------------------------------------ memcpy loop accelerator */

/*
 * Recognize the hot byte-copy loop emitted by mythroad/string.c:
 *
 *   ldrb  Rt, [Rs], #1
 *   subs  Rc, Rc, #1
 *   strb  Rt, [Rd], #1
 *   bhs   loop
 *
 * At the taken bhs we have already copied one byte; Rc is the remaining count
 * minus one.  Copy the rest in one host memmove(), leaving the architectural
 * state exactly as the loop would (Rc = -1, C = 0, N = 1, Z = 0).
 */
static int arm_try_memcpy_loop(uc_engine *uc, uint32_t br_pc, uint32_t target) {
    static int disabled = -1;
    if (disabled < 0) disabled = getenv("ARM_CORE_NO_MEMCPY") != NULL;
    if (disabled) return 0;
    uint32_t i0 = ld32(uc, target);
    uint32_t i1 = ld32(uc, target + 4);
    uint32_t i2 = ld32(uc, target + 8);
    uint32_t i3 = ld32(uc, target + 12);
    if (uc->error) return 0;

    if ((i0 & 0x0FF00FFFu) != 0x04D00001u) return 0; /* ldrb Rt,[Rs],#1  */
    unsigned rt0 = (i0 >> 12) & 0xF;
    unsigned rs = (i0 >> 16) & 0xF;

    unsigned rc = (i1 >> 16) & 0xF;
    if ((i1 & 0x0FFF0FFFu) != 0x02500001u) return 0; /* subs Rc,Rc,#1   */
    if (((i1 >> 12) & 0xF) != rc) return 0;

    if ((i2 & 0x0FF00FFFu) != 0x04C00001u) return 0; /* strb Rt,[Rd],#1 */
    unsigned rd = (i2 >> 16) & 0xF;
    if (((i2 >> 12) & 0xF) != rt0) return 0;

    if ((i3 & 0x0F000000u) != 0x0A000000u) return 0; /* b<cond>         */
    if (((i3 >> 28) & 0xF) != 2) return 0;           /* bhs             */
    int32_t off = (int32_t)(i3 << 8) >> 6;
    uint32_t i3_target = (target + 12) + 8 + (uint32_t)off;
    if (i3_target != target) return 0;
    if (br_pc != target + 12) return 0;

    uint32_t n = uc->r[rc] + 1;
    if (n < 16) return 0;
    if (n == 0) return 0;

    uint32_t src = uc->r[rs];
    uint32_t dst = uc->r[rd];

    /* The original loop copies forward.  For dst > src overlapping ranges a
     * host memmove() would differ, so fall back to the interpreter. */
    if (dst > src && dst < src + n) return 0;

    uc_region *sr = region_of(uc, src);
    uc_region *dr = region_of(uc, dst);
    if (!sr || !dr) return 0;
    if ((uint64_t)(src - sr->base) + n > sr->size) return 0;
    if ((uint64_t)(dst - dr->base) + n > dr->size) return 0;

    memmove(dr->ptr + (dst - dr->base), sr->ptr + (src - sr->base), n);

    uc->r[rs] += n;
    uc->r[rd] += n;
    uc->r[rc] = 0xFFFFFFFFu;
    set_nz(uc, 0xFFFFFFFFu);
    set_c(uc, 0);
    uc->r[REG_PC] = target + 16; /* fall through after bhs */
    return 1;
}

/* ------------------------------------------------------------------ ARM execution */

static void arm_execute(uc_engine *uc, uint32_t pc);

static void arm_data_processing(uc_engine *uc, uint32_t insn, uint32_t pc) {
    unsigned opcode = (insn >> 21) & 0xF;
    int s = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rd = (insn >> 12) & 0xF;

    int shcarry = 0, shvalid = 0;
    uint32_t op2 = arm_operand2(uc, insn, pc, &shcarry, &shvalid);
    uint32_t op1 = reg_read(uc, rn, pc);
    uint32_t res = 0;
    int write = 1;

    switch (opcode) {
    case 0x0: /* AND */
        res = op1 & op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    case 0x1: /* EOR */
        res = op1 ^ op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    case 0x2: /* SUB */
        res = sub_flags(uc, op1, op2, 0, s);
        break;
    case 0x3: /* RSB */
        res = sub_flags(uc, op2, op1, 0, s);
        break;
    case 0x4: /* ADD */
        res = add_flags(uc, op1, op2, 0, s);
        break;
    case 0x5: /* ADC */
        res = add_flags(uc, op1, op2, get_c(uc), s);
        break;
    case 0x6: /* SBC */
        res = sub_flags(uc, op1, op2, get_c(uc) ? 0 : 1, s);
        break;
    case 0x7: /* RSC */
        res = sub_flags(uc, op2, op1, get_c(uc) ? 0 : 1, s);
        break;
    case 0x8: /* TST */
        res = op1 & op2;
        set_nz(uc, res);
        if (shvalid) set_c(uc, shcarry);
        write = 0;
        break;
    case 0x9: /* TEQ */
        res = op1 ^ op2;
        set_nz(uc, res);
        if (shvalid) set_c(uc, shcarry);
        write = 0;
        break;
    case 0xA: /* CMP */
        res = sub_flags(uc, op1, op2, 0, 1);
#ifdef ARM_CORE_DEBUG
        if (pc == 0x97754u) {
            fprintf(stderr, "[cmpdbg] op1=%08x op2=%08x res=%08x cpsr=%08x\n",
                    op1, op2, res, uc->cpsr);
            fflush(stderr);
        }
#endif
        write = 0;
        break;
    case 0xB: /* CMN */
        add_flags(uc, op1, op2, 0, 1);
        write = 0;
        break;
    case 0xC: /* ORR */
        res = op1 | op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    case 0xD: /* MOV */
        res = op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    case 0xE: /* BIC */
        res = op1 & ~op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    default: /* 0xF MVN */
        res = ~op2;
        if (s) { set_nz(uc, res); if (shvalid) set_c(uc, shcarry); }
        break;
    }

    if (write) {
        if (rd == REG_PC) {
            uc->r[REG_PC] = res & ~3u;
        } else {
            uc->r[rd] = res;
        }
    }
}

static void arm_multiply(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int accumulate = (insn >> 21) & 1;
    int s = (insn >> 20) & 1;
    unsigned rd = (insn >> 16) & 0xF;
    unsigned rn = (insn >> 12) & 0xF;
    unsigned rs = (insn >> 8) & 0xF;
    unsigned rm = insn & 0xF;

    uint32_t result = reg_read(uc, rm, pc) * reg_read(uc, rs, pc);
    if (accumulate) result += reg_read(uc, rn, pc);
    if (s) set_nz(uc, result);
    if (rd == REG_PC) uc->r[REG_PC] = result & ~3u;
    else uc->r[rd] = result;
}

static void arm_multiply_long(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int sign = (insn >> 22) & 1;
    int accumulate = (insn >> 21) & 1;
    int s = (insn >> 20) & 1;
    unsigned rdhi = (insn >> 16) & 0xF;
    unsigned rdlo = (insn >> 12) & 0xF;
    unsigned rs = (insn >> 8) & 0xF;
    unsigned rm = insn & 0xF;

    uint32_t a = reg_read(uc, rm, pc);
    uint32_t b = reg_read(uc, rs, pc);
    uint64_t result;
    if (sign) {
        result = (uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b);
    } else {
        result = (uint64_t)a * (uint64_t)b;
    }
    if (accumulate) {
        uint64_t old = ((uint64_t)reg_read(uc, rdhi, pc) << 32) |
                       reg_read(uc, rdlo, pc);
        result += old;
    }
    uc->r[rdlo] = (uint32_t)result;
    uc->r[rdhi] = (uint32_t)(result >> 32);
    if (s) {
        set_nz(uc, (uint32_t)result);
        if (result == 0) uc->cpsr |= CPSR_Z;
        else uc->cpsr &= ~CPSR_Z;
        if (result & 0x8000000000000000ull) uc->cpsr |= CPSR_N;
        else uc->cpsr &= ~CPSR_N;
    }
}

static int32_t sign_extend32(uint32_t v, int bits) {
    uint32_t m = 1u << (bits - 1);
    v &= (bits == 32) ? 0xFFFFFFFFu : ((1u << bits) - 1);
    return (int32_t)((v ^ m) - m);
}

static void arm_halfword_multiply(uc_engine *uc, uint32_t insn, uint32_t pc) {
    unsigned rd = (insn >> 16) & 0xF;  /* Rd (or RdHi) */
    unsigned ra = (insn >> 12) & 0xF;  /* Ra (or RdLo) */
    unsigned rm = (insn >> 8) & 0xF;
    unsigned rn = insn & 0xF;
    unsigned kind = (insn >> 21) & 3;
    int x = (insn >> 5) & 1; /* Rn half: 0=bottom, 1=top */
    int y = (insn >> 6) & 1; /* Rm half: 0=bottom, 1=top */

    uint32_t a = reg_read(uc, rn, pc);
    uint32_t b = reg_read(uc, rm, pc);
    uint32_t av = x ? (a >> 16) : (a & 0xFFFF);
    uint32_t bv = y ? (b >> 16) : (b & 0xFFFF);
    int32_t sa = (int16_t)av;
    int32_t sb = (int16_t)bv;

    if (kind == 0) { /* SMLAxy */
        int32_t res = sa * sb + (int32_t)reg_read(uc, ra, pc);
        uc->r[rd] = (uint32_t)res;
    } else if (kind == 1) { /* SMLAWy / SMULWy */
        int accumulate = ((insn >> 5) & 1) == 0;
        int32_t res = (int32_t)((int64_t)sa * (int32_t)b >> 16);
        if (accumulate) res += (int32_t)reg_read(uc, ra, pc);
        uc->r[rd] = (uint32_t)res;
    } else if (kind == 2) { /* SMLALxy */
        uint64_t old = ((uint64_t)reg_read(uc, rd, pc) << 32) |
                       reg_read(uc, ra, pc);
        int64_t res = (int64_t)sa * (int64_t)sb + (int64_t)old;
        uc->r[ra] = (uint32_t)res;
        uc->r[rd] = (uint32_t)((uint64_t)res >> 32);
    } else { /* SMULxy */
        int32_t res = sa * sb;
        uc->r[rd] = (uint32_t)res;
    }
}

static void arm_extra_load_store(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int p = (insn >> 24) & 1;
    int u = (insn >> 23) & 1;
    int i = (insn >> 22) & 1;   /* extra load/store: bit22, not bit25 */
    int w = (insn >> 21) & 1;
    int l = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rd = (insn >> 12) & 0xF;
    uint32_t offset;
    if (i) offset = ((insn >> 4) & 0xF0) | (insn & 0xF);
    else offset = reg_read(uc, insn & 0xF, pc);

    uint32_t base = reg_read(uc, rn, pc);
    uint32_t addr = u ? base + offset : base - offset;
    uint32_t wb = p ? addr : addr;

    if (!p) {
        /* post-index: offset applied, base written back */
        wb = addr;
        addr = base;
    }

    unsigned kind = (insn >> 5) & 3; /* 1=half, 2=sign byte/double, 3=sign half/strd */

    if (kind == 1) {
        if (l) {
            uint32_t v = ld16(uc, addr);
            if (rd == REG_PC) {
                uc->r[REG_PC] = v & ~1u;
                uc->cpsr = (uc->cpsr & ~CPSR_T) |
                           ((v & 1) ? CPSR_T : 0);
            } else uc->r[rd] = v;
        } else {
            st16(uc, addr, (uint16_t)reg_read(uc, rd, pc));
        }
    } else if (kind == 2) {
        /* LDRSB (L=1); LDRD (L=0) is routed to arm_ldrd_strd. */
        uint32_t v = (uint32_t)(int32_t)(int8_t)ld8(uc, addr);
        if (rd == REG_PC) {
            uc->r[REG_PC] = v & ~1u;
            uc->cpsr = (uc->cpsr & ~CPSR_T) | ((v & 1) ? CPSR_T : 0);
        } else uc->r[rd] = v;
    } else { /* kind == 3 */
        /* LDRSH (L=1); STRD (L=0) is routed to arm_ldrd_strd. */
        uint32_t v = (uint32_t)(int32_t)(int16_t)ld16(uc, addr);
        if (rd == REG_PC) {
            uc->r[REG_PC] = v & ~1u;
            uc->cpsr = (uc->cpsr & ~CPSR_T) | ((v & 1) ? CPSR_T : 0);
        } else uc->r[rd] = v;
    }

    if (!(l && rd == rn)) {
        if (p && w) {
            if (rn != REG_PC) uc->r[rn] = wb;
        } else if (!p) {
            if (rn != REG_PC) uc->r[rn] = wb;
        }
    }
}

static void arm_ldrd_strd(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int p = (insn >> 24) & 1;
    int u = (insn >> 23) & 1;
    int i = (insn >> 22) & 1;   /* extra load/store: bit22, not bit25 */
    int w = (insn >> 21) & 1;
    int l = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rd = (insn >> 12) & 0xF;
    uint32_t offset;
    if (i) offset = ((insn >> 4) & 0xF0) | (insn & 0xF);
    else offset = reg_read(uc, insn & 0xF, pc);

    uint32_t base = reg_read(uc, rn, pc);
    uint32_t addr = u ? base + offset : base - offset;
    if (!p) addr = base;
    if (l) {
        uint32_t lo = ld32(uc, addr);
        uint32_t hi = ld32(uc, addr + 4);
        if (rd != REG_PC) uc->r[rd] = lo;
        if (rd + 1 < 16) uc->r[rd + 1] = hi;
    } else {
        uint32_t lo = reg_read(uc, rd, pc);
        uint32_t hi = (rd + 1 < 16) ? uc->r[rd + 1] : pc + 12;
        st32(uc, addr, lo);
        st32(uc, addr + 4, hi);
    }

    if ((p && w) || !p) {
        uint32_t wb = u ? base + offset : base - offset;
        if (!p) wb = base + offset;
        if (rn != REG_PC) uc->r[rn] = wb;
    }
}

static void arm_psr(uc_engine *uc, uint32_t insn) {
    if ((insn & 0x0FBF0FFFu) == 0x010F0000u) {
        /* MRS */
        unsigned rd = (insn >> 12) & 0xF;
        uint32_t v = ((insn >> 22) & 1) ? uc->spsr : uc->cpsr;
        if (rd != REG_PC) uc->r[rd] = v;
    } else {
        /* MSR */
        unsigned rm = insn & 0xF;
        uint32_t v;
        if (insn & (1u << 25)) {
            uint32_t imm = insn & 0xFF;
            unsigned rot = ((insn >> 8) & 0xF) * 2;
            v = ror32(imm, rot);
        } else {
            v = reg_read(uc, rm, 0);
        }        unsigned mask = (insn >> 16) & 0xF;
        if (mask & 1) uc->cpsr = (uc->cpsr & ~0xFF) | (v & 0xFF);
        if (mask & 8) uc->cpsr = (uc->cpsr & 0x00FFFFFF) | (v & 0xFF000000);
        if (mask & 4) uc->cpsr = (uc->cpsr & 0xFF00FFFF) | (v & 0x00FF0000);
        if (mask & 2) uc->cpsr = (uc->cpsr & 0xFFFF00FF) | (v & 0x0000FF00);
        /* Keep the interpreter in user mode and preserve T. */
        uc->cpsr = (uc->cpsr & ~0x1Fu) | CPSR_MODE_USER;
    }
}

static void arm_swap(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int b = (insn >> 22) & 1;
    int l = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rd = (insn >> 12) & 0xF;
    unsigned rm = insn & 0xF;
    uint32_t addr = reg_read(uc, rn, pc);
    uint32_t v = reg_read(uc, rm, pc);
    if (b) {
        uint32_t old = ld8(uc, addr);
        st8(uc, addr, (uint8_t)v);
        if (l) uc->r[rd] = old;
    } else {
        uint32_t old = ld32(uc, addr);
        st32(uc, addr, v);
        if (l) uc->r[rd] = old;
    }
}

static void arm_clz(uc_engine *uc, uint32_t insn) {
    unsigned rd = (insn >> 12) & 0xF;
    unsigned rm = insn & 0xF;
    uint32_t v = uc->r[rm];
    uint32_t n = 0;
    if (v == 0) {
        n = 32;
    } else {
        while (!(v & 0x80000000u)) {
            v <<= 1;
            n++;
        }
    }
    if (rd != REG_PC) uc->r[rd] = n;
    set_nz(uc, n);
}

static void arm_qadd(uc_engine *uc, uint32_t insn, uint32_t pc) {
    unsigned op = (insn >> 21) & 3;
    unsigned rd = (insn >> 12) & 0xF;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rm = insn & 0xF;
    int32_t a = (int32_t)reg_read(uc, rm, pc);
    int32_t b;
    if (op == 2 || op == 3) {
        int64_t d = (int64_t)a * 2;
        if (d > INT32_MAX) { d = INT32_MAX; uc->cpsr |= CPSR_Q; }
        if (d < INT32_MIN) { d = INT32_MIN; uc->cpsr |= CPSR_Q; }
        a = (int32_t)d;
    }
    b = (int32_t)reg_read(uc, rn, pc);
    int64_t sum;
    if (op == 1 || op == 3) sum = (int64_t)a - b;
    else sum = (int64_t)a + b;
    if (sum > INT32_MAX) { sum = INT32_MAX; uc->cpsr |= CPSR_Q; }
    if (sum < INT32_MIN) { sum = INT32_MIN; uc->cpsr |= CPSR_Q; }
    uc->r[rd] = (uint32_t)sum;
    set_nz(uc, (uint32_t)sum);
}

static void arm_single_transfer(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int i = (insn >> 25) & 1;
    int p = (insn >> 24) & 1;
    int u = (insn >> 23) & 1;
    int b = (insn >> 22) & 1;
    int w = (insn >> 21) & 1;
    int l = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    unsigned rd = (insn >> 12) & 0xF;

    uint32_t offset;
    if (i) {
        /* Register offset: bits 11-0, shifted by the immediate in bits 11-7. */
        unsigned rm = insn & 0xF;
        unsigned type = (insn >> 5) & 3;
        uint32_t amount = (insn >> 7) & 0x1F;
        int c = 0, valid = 0;
        offset = shift_imm(uc, type, reg_read(uc, rm, pc), amount, &c, &valid);
    } else {
        offset = insn & 0xFFF;
    }

    uint32_t base = reg_read(uc, rn, pc);
    uint32_t addr = u ? base + offset : base - offset;
    if (!p) addr = base;

    if (l) {
        uint32_t v;
        if (b) v = ld8(uc, addr);
        else v = arm_ldr_word(uc, addr);
        /* Writeback first: if Rd == Rn the loaded value must win. */
        if ((p && w) || !p) {
            uint32_t wb = u ? base + offset : base - offset;
            if (rn != REG_PC) uc->r[rn] = wb;
        }
        if (rd == REG_PC) {
            uc->r[REG_PC] = v & ~1u;
            uc->cpsr = (uc->cpsr & ~CPSR_T) |
                       ((v & 1) ? CPSR_T : 0);
        } else {
            uc->r[rd] = v;
        }
    } else {
        uint32_t v = reg_read(uc, rd, pc);
        if (b) st8(uc, addr, (uint8_t)v);
        else arm_str_word(uc, addr, v);
        if ((p && w) || !p) {
            uint32_t wb = u ? base + offset : base - offset;
            if (rn != REG_PC) uc->r[rn] = wb;
        }
    }
}

static void arm_block_transfer(uc_engine *uc, uint32_t insn, uint32_t pc) {
    int p = (insn >> 24) & 1;
    int u = (insn >> 23) & 1;
    int s = (insn >> 22) & 1;
    int w = (insn >> 21) & 1;
    int l = (insn >> 20) & 1;
    unsigned rn = (insn >> 16) & 0xF;
    uint32_t list = insn & 0xFFFF;
    (void)s;

    uint32_t base = reg_read(uc, rn, pc);
    int count = 0;
    for (int i = 0; i < 16; i++) if (list & (1u << i)) count++;
    if (count == 0) {
        /* ARMv5: an empty list transfers PC only. */
        if (l) {
            uc->r[REG_PC] = ld32(uc, base) & ~3u;
        } else {
            st32(uc, base, pc + 12);
        }
        if (w && rn != REG_PC) {
            uc->r[rn] = u ? base + 4 : base - 4;
        }
        return;
    }

    uint32_t start;
    if (p && u) start = base + 4;            /* IB */
    else if (p && !u) start = base - 4 * count; /* DB */
    else if (!p && u) start = base;          /* IA */
    else start = base - 4 * count + 4;       /* DA */

    uint32_t addr = start;
    int loaded_pc = 0;
    uint32_t loaded_pc_value = 0;
    for (int i = 0; i < 16; i++) {
        if (list & (1u << i)) {
            if (l) {
                uint32_t v = ld32(uc, addr);
                if (i == REG_PC) { loaded_pc = 1; loaded_pc_value = v; }
                else uc->r[i] = v;
            } else {
                uint32_t v = (i == REG_PC) ? (pc + 12) : uc->r[i];
                st32(uc, addr, v);
            }
            addr += 4;
        }
    }

    if (w) {
        if (l && (list & (1u << rn))) {
            /* base in list: loaded value wins, no writeback */
        } else {
            uc->r[rn] = u ? base + 4 * count : base - 4 * count;
        }
    }
    if (loaded_pc) {
        uc->r[REG_PC] = loaded_pc_value & ~1u;
        uc->cpsr = (uc->cpsr & ~CPSR_T) |
                   ((loaded_pc_value & 1) ? CPSR_T : 0);
    }
}

static void arm_branch(uc_engine *uc, uint32_t insn, uint32_t pc) {
    unsigned cond = (insn >> 28) & 0xF;
    int link = (insn >> 24) & 1;
    int32_t off = (int32_t)(insn << 8) >> 6;
    uint32_t target = pc + 8 + (uint32_t)off;

    if (cond == 2 && link == 0 && target < pc) {
        if (arm_try_memcpy_loop(uc, pc, target)) return;
    }
    if (link) uc->r[REG_LR] = pc + 4;
    uc->r[REG_PC] = target & ~3u;
}

static void arm_bx(uc_engine *uc, uint32_t insn, uint32_t pc) {
    unsigned rm = insn & 0xF;
    uint32_t target = reg_read(uc, rm, pc);
    if ((insn & 0x0FFFFFF0u) == 0x012FFF30u) {
        uc->r[REG_LR] = pc + 4;
    }
    uc->r[REG_PC] = target & ~1u;
    uc->cpsr = (uc->cpsr & ~CPSR_T) | ((target & 1) ? CPSR_T : 0);
}

static void arm_execute(uc_engine *uc, uint32_t pc) {
    uint32_t insn = ld32_fetch(uc, pc & ~3u);
    if (uc->error) return;

#ifdef ARM_CORE_DEBUG
    {
        static unsigned dbg_count;
        if (dbg_count < 300) {
            fprintf(stderr, "[arm] pc=%08x insn=%08x r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x sp=%08x lr=%08x cpsr=%08x\n",
                    pc, insn, uc->r[0], uc->r[1], uc->r[2], uc->r[3],
                    uc->r[4], uc->r[13], uc->r[14], uc->cpsr);
            fflush(stderr);
        }
        dbg_count++;
    }
#endif

    unsigned cond = insn >> 28;
    uint32_t next = pc + 4;

#ifdef ARM_CORE_DEBUG
    if (pc == 0x97754u || pc == 0x97758u) {
        static unsigned n97754;
        fprintf(stderr, "[p97754] pc=%08x n=%u r0=%08x r1=%08x flags=%01x\n",
                pc, n97754++, uc->r[0], uc->r[1], (uc->cpsr >> 28) & 0xF);
        fflush(stderr);
    }
    if (pc == 0x9775Cu) {
        static unsigned n9775c;
        fprintf(stderr, "[p9775c] n=%u r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x sp=%08x lr=%08x flags=%01x mem:",
                n9775c++, uc->r[0], uc->r[1], uc->r[2], uc->r[3], uc->r[4], uc->r[5],
                uc->r[6], uc->r[7], uc->r[8], uc->r[9], uc->r[10], uc->r[11], uc->r[12],
                uc->r[13], uc->r[14], (uc->cpsr >> 28) & 0xF);
        {
            uint32_t m[16];
            if (mem_read_raw(uc, uc->r[4], m, sizeof(m)) == 0)
                for (int i = 0; i < 16; i++) fprintf(stderr, " %08x", m[i]);
        }
        fprintf(stderr, "\n");
    }
    if (pc == 0xA16CCu) {
        fprintf(stderr, "[alloc] size=%08x lr=%08x\n", uc->r[0], uc->r[14]);
    }
    if (pc == 0xA1788u || pc == 0xA17E0u) {
        uint32_t caller = 0;
        mem_read_raw(uc, uc->r[13] + 12, &caller, 4);
        fprintf(stderr, "[allocret] ptr=%08x lr=%08x caller=%08x\n",
                uc->r[0], uc->r[14], caller);
    }
    if (pc == 0xA17FCu) {
        uint32_t caller = 0;
        mem_read_raw(uc, uc->r[13] + 12, &caller, 4);
        fprintf(stderr, "[allocfail] lr=%08x caller=%08x\n", uc->r[14], caller);
    }
    if (pc == 0x87058u || pc == 0x87104u || pc == 0x87194u || pc == 0x871B4u ||
        pc == 0x91C38u || pc == 0x91C3Cu || pc == 0xA16CCu || pc == 0xA240Cu ||
        pc == 0x8D850u || pc == 0x8D858u || pc == 0x8D864u) {
        fprintf(stderr, "[probe] pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x r6=%08x lr=%08x sp=%08x flags=%01x",
                pc, uc->r[0], uc->r[1], uc->r[2], uc->r[3], uc->r[6],
                uc->r[14], uc->r[13], (uc->cpsr >> 28) & 0xF);
        if (pc == 0x87058u || pc == 0x87194u) {
            uint8_t buf[16];
            uint32_t src = (pc == 0x87058u) ? uc->r[0] : uc->r[4];
            mem_read_raw(uc, src, buf, sizeof(buf));
            fprintf(stderr, " src:");
            for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", buf[i]);
        }
        if (pc == 0xA240Cu) {
            char fmt[64];
            if (mem_read_raw(uc, uc->r[2], fmt, sizeof(fmt) - 1) == 0) {
                fmt[sizeof(fmt) - 1] = 0;
                fprintf(stderr, " fmt='%s'", fmt);
            }
        }
        if (pc == 0x8D858u) {
            uint8_t buf[16];
            mem_read_raw(uc, uc->r[0] - 8, buf, sizeof(buf));
            fprintf(stderr, " mem:");
            for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", buf[i]);
        }
        if (pc == 0xA16CCu && uc->r[14] == 0x8D460u) {
            uint32_t pool[16];
            mem_read_raw(uc, 0x282AC4u, pool, sizeof(pool));
            fprintf(stderr, " pool:");
            for (int i = 0; i < 16; i++) fprintf(stderr, " %08x", pool[i]);
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    if (pc == 0xAC104u) {
        fprintf(stderr, "[strcpy-start] r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x src:",
                uc->r[0], uc->r[1], uc->r[2], uc->r[3], uc->r[14], uc->r[13]);
        if (region_of(uc, uc->r[1])) {
            for (int i = 0; i < 32; i++) {
                uc_region *rr = region_of(uc, uc->r[1] + i);
                fprintf(stderr, " %02x", rr ? rr->ptr[(uc->r[1] + i) - rr->base] : 0);
            }
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    if (pc == 0xAC10Cu) {
        fprintf(stderr, "[strcpy] pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x\n",
                pc, uc->r[0], uc->r[1], uc->r[2], uc->r[3], uc->r[14], uc->r[13]);
        fflush(stderr);
    }
#endif

    if (cond == 0xF) {
        if ((insn & 0x0E000000u) == 0x0A000000u) {
            /* BLX (immediate) */
            uint32_t imm = insn & 0xFFFFFF;
            int32_t off = ((int32_t)(imm << 8) >> 6) |
                          (int32_t)(((insn >> 24) & 1) << 1);
            uint32_t target = pc + 8 + (uint32_t)off;
            uc->r[REG_LR] = pc + 4;
            uc->r[REG_PC] = target & ~3u;
            uc->cpsr |= CPSR_T; /* BLX (immediate) switches to Thumb */
        } else {
            /* PLD and other unconditional hints: NOP */
            uc->r[REG_PC] = next;
        }
        return;
    }

    if (!cond_ok(uc, cond)) {
        uc->r[REG_PC] = next;
        return;
    }

    /* Branch and exchange group. */
    if ((insn & 0x0E000000u) == 0x0A000000u) {
        arm_branch(uc, insn, pc);
        return;
    }
    if ((insn & 0x0FFFFFF0u) == 0x012FFF10u ||
        (insn & 0x0FFFFFF0u) == 0x012FFF30u) {
        arm_bx(uc, insn, pc);
        return;
    }

    /* Block transfer. */
    if ((insn & 0x0E000000u) == 0x08000000u) {
        arm_block_transfer(uc, insn, pc);
        if (uc->r[REG_PC] == pc) uc->r[REG_PC] = next;
        return;
    }

    /* Single data transfer (bits 27-26 == 01). */
    if ((insn & 0x0C000000u) == 0x04000000u) {
        arm_single_transfer(uc, insn, pc);
        if (uc->r[REG_PC] == pc) uc->r[REG_PC] = next;
        return;
    }

    /* Coprocessor / SWI (bits 27-26 == 11). */
    if ((insn & 0x0C000000u) == 0x0C000000u) {
        uc->error = UC_ERR_INSN_INVALID;
        uc->stopped = 1;
#ifdef ARM_CORE_DEBUG
        fprintf(stderr, "[arm_core] coprocessor/SWI at %08x: %08x\n", pc, insn);
#endif
        return;
    }

    /* Bits 27-26 == 00: data processing, multiply, extra load/store, PSR. */
    if ((insn & 0x0FBF0FFFu) == 0x010F0000u) {
        arm_psr(uc, insn);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0FB0F000u) == 0x0120F000u ||
        (insn & 0x0FB0F000u) == 0x0320F000u) {
        arm_psr(uc, insn);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0FB00FF0u) == 0x01000090u) {
        arm_swap(uc, insn, pc);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0FFF0FF0u) == 0x016F0F10u) {
        arm_clz(uc, insn);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0F9000F0u) == 0x01000050u) {
        arm_qadd(uc, insn, pc);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0F8000F0u) == 0x01000080u && (insn & (1u << 20)) == 0) {
        arm_halfword_multiply(uc, insn, pc);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0F8000F0u) == 0x00800090u) {
        arm_multiply_long(uc, insn, pc);
        uc->r[REG_PC] = next;
        return;
    }
    if ((insn & 0x0FC000F0u) == 0x00000090u) {
        arm_multiply(uc, insn, pc);
        uc->r[REG_PC] = next;
        return;
    }

    /* Extra load/store: bits 7-4 == 1011, 1101, 1111. */
    {
        unsigned sh = (insn >> 5) & 3;
        if ((insn & 0x0E000090u) == 0x00000090u && sh != 0) {
            if (((insn >> 4) & 0xF) == 0xD && !((insn >> 20) & 1)) {
                arm_ldrd_strd(uc, insn, pc);
            } else if (((insn >> 4) & 0xF) == 0xF && !((insn >> 20) & 1)) {
                arm_ldrd_strd(uc, insn, pc);
            } else {
                arm_extra_load_store(uc, insn, pc);
            }
            uc->r[REG_PC] = next;
            return;
        }
    }

    /* Data processing. */
    arm_data_processing(uc, insn, pc);
    if (uc->r[REG_PC] == pc) {
        uc->r[REG_PC] = next;
    }
}

/* ------------------------------------------------------------------ Thumb execution */

static void thumb_branch(uc_engine *uc, uint32_t target, int thumb) {
    uc->r[REG_PC] = target & ~1u;
    if (thumb) uc->cpsr |= CPSR_T;
    else uc->cpsr &= ~CPSR_T;
}

/* MOV PC / ADD PC inside Thumb stay in Thumb state. */
static void thumb_set_pc(uc_engine *uc, uint32_t v) {
    uc->r[REG_PC] = v & ~1u;
    uc->cpsr |= CPSR_T;
}

/*
 * Thumb POP {PC} (and, for completeness, LDR PC) is an interworking
 * branch: bit[0] of the loaded value selects ARM or Thumb.  A Thumb
 * function returning to an ARM caller must clear T here.
 */
static void thumb_set_pc_exchange(uc_engine *uc, uint32_t v) {
    uc->r[REG_PC] = v & ~1u;
    uc->cpsr = (uc->cpsr & ~CPSR_T) | ((v & 1) ? CPSR_T : 0);
}

#ifdef ARM_CORE_DEBUG
#define T32_SLOTS 8192
typedef struct {
    uint32_t key;      /* (h0 << 16) | h1; 0 = empty */
    uint32_t count;
    uint8_t implemented;
} t32_slot;

static t32_slot g_t32[T32_SLOTS];
static int g_t32_atexit;

static unsigned t32_hash(uint32_t key) {
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    return key & (T32_SLOTS - 1);
}

static void t32_dump(void) {
    FILE *f = fopen("thumb32.txt", "a");
    if (f) {
        for (unsigned i = 0; i < T32_SLOTS; i++) {
            if (g_t32[i].key)
                fprintf(f, "%08x %u %u\n", g_t32[i].key,
                        g_t32[i].count, g_t32[i].implemented);
        }
        fclose(f);
    }
    memset(g_t32, 0, sizeof(g_t32));
}

static void t32_add(uint32_t h0, uint32_t h1, int implemented) {
    uint32_t key = (h0 << 16) | h1;
    unsigned start = t32_hash(key);
    if (!g_t32_atexit) {
        atexit(t32_dump);
        g_t32_atexit = 1;
    }
    for (unsigned n = 0; n < T32_SLOTS; n++) {
        unsigned i = (start + n) & (T32_SLOTS - 1);
        if (g_t32[i].key == key) {
            g_t32[i].count++;
            if (implemented) g_t32[i].implemented = 1;
            return;
        }
        if (g_t32[i].key == 0) {
            g_t32[i].key = key;
            g_t32[i].count = 1;
            g_t32[i].implemented = (uint8_t)implemented;
            return;
        }
    }
    /* Table full: drop the sample; 8192 distinct pairs is far above
     * anything the test corpus should produce. */
}
#endif

static void thumb_execute(uc_engine *uc, uint32_t pc) {
    uint32_t insn = ld16_fetch(uc, pc);
    if (uc->error) return;
    uint32_t next = pc + 2;

#ifdef ARM_CORE_DEBUG
    /* Thumb-2 32-bit prefix.  Only BL/BLX are implemented so far;
     * record every pair so M1.2 can prioritise the real workload. */
    if ((insn & 0xF800) == 0xE800) {
        uint32_t second = ld16_fetch(uc, pc + 2);
        if (!uc->error) t32_add(insn, second, 0);
        uc->error = UC_ERR_INSN_INVALID;
        uc->stopped = 1;
        return;
    }
#endif

    if (insn < 0x1800) {
        /* LSL/LSR/ASR immediate */
        unsigned op = (insn >> 11) & 3;
        unsigned rd = insn & 7;
        unsigned rs = (insn >> 3) & 7;
        unsigned imm = (insn >> 6) & 0x1F;
        if (op == 3) {
            uc->error = UC_ERR_INSN_INVALID;
            uc->stopped = 1;
            return;
        }
        int c = 0, valid = 0;
        uint32_t v = shift_imm(uc, op, uc->r[rs], imm, &c, &valid);
        uc->r[rd] = v;
        set_nz(uc, v);
        if (valid) set_c(uc, c);
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x2000) {
        /* ADD/SUB register or imm3 */
        unsigned op = (insn >> 9) & 3;
        unsigned rd = insn & 7;
        unsigned rs = (insn >> 3) & 7;
        uint32_t v;
        if (op == 0 || op == 1) {
            unsigned rn = (insn >> 6) & 7;
            v = (op == 0) ? add_flags(uc, uc->r[rs], uc->r[rn], 0, 1)
                          : sub_flags(uc, uc->r[rs], uc->r[rn], 0, 1);
        } else {
            unsigned imm = (insn >> 6) & 7;
            v = (op == 2) ? add_flags(uc, uc->r[rs], imm, 0, 1)
                          : sub_flags(uc, uc->r[rs], imm, 0, 1);
        }
        uc->r[rd] = v;
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x4000) {
        /* MOV/CMP/ADD/SUB imm8 */
        unsigned op = (insn >> 11) & 3;
        unsigned rd = (insn >> 8) & 7;
        uint32_t imm = insn & 0xFF;
        if (op == 0) {
            uc->r[rd] = imm;
            set_nz(uc, imm);
        } else if (op == 1) {
            sub_flags(uc, uc->r[rd], imm, 0, 1);
        } else if (op == 2) {
            uc->r[rd] = add_flags(uc, uc->r[rd], imm, 0, 1);
        } else {
            uc->r[rd] = sub_flags(uc, uc->r[rd], imm, 0, 1);
        }
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x4400) {
        /* ALU operations */
        unsigned op = (insn >> 6) & 0xF;
        unsigned rd = insn & 7;
        unsigned rs = (insn >> 3) & 7;
        uint32_t a = uc->r[rd];
        uint32_t b = uc->r[rs];
        uint32_t res;
        int c, valid;
        switch (op) {
        case 0x0: res = a & b; uc->r[rd] = res; set_nz(uc, res); break;
        case 0x1: res = a ^ b; uc->r[rd] = res; set_nz(uc, res); break;
        case 0x2: res = shift_reg_amount(uc, 0, a, b, &c, &valid); uc->r[rd] = res; set_nz(uc, res); if (valid) set_c(uc, c); break;
        case 0x3: res = shift_reg_amount(uc, 1, a, b, &c, &valid); uc->r[rd] = res; set_nz(uc, res); if (valid) set_c(uc, c); break;
        case 0x4: res = shift_reg_amount(uc, 2, a, b, &c, &valid); uc->r[rd] = res; set_nz(uc, res); if (valid) set_c(uc, c); break;
        case 0x5: res = add_flags(uc, a, b, get_c(uc), 1); uc->r[rd] = res; break;
        case 0x6: res = sub_flags(uc, a, b, get_c(uc) ? 0 : 1, 1); uc->r[rd] = res; break;
        case 0x7: res = shift_reg_amount(uc, 3, a, b, &c, &valid); uc->r[rd] = res; set_nz(uc, res); if (valid) set_c(uc, c); break;
        case 0x8: res = a & b; set_nz(uc, res); break;
        case 0x9: res = sub_flags(uc, 0, b, 0, 1); uc->r[rd] = res; break;
        case 0xA: sub_flags(uc, a, b, 0, 1); break;
        case 0xB: add_flags(uc, a, b, 0, 1); break;
        case 0xC: res = a | b; uc->r[rd] = res; set_nz(uc, res); break;
        case 0xD: res = a * b; uc->r[rd] = res; set_nz(uc, res); break;
        case 0xE: res = a & ~b; uc->r[rd] = res; set_nz(uc, res); break;
        default: res = ~b; uc->r[rd] = res; set_nz(uc, res); break;
        }
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x4800) {
        /* Hi register operations / BX */
        unsigned op = (insn >> 8) & 3;
        unsigned rd = (insn & 7) | ((insn >> 4) & 8);
        unsigned rs = (insn >> 3) & 0xF;
        uint32_t a = (rd == REG_PC) ? (pc + 4) : uc->r[rd];
        uint32_t b = (rs == REG_PC) ? (pc + 4) : uc->r[rs];
        if (op == 0) {
            uint32_t res = a + b;
            if (rd == REG_PC) thumb_set_pc(uc, res);
            else uc->r[rd] = res;
        } else if (op == 1) {
            sub_flags(uc, a, b, 0, 1);
        } else if (op == 2) {
            if (rd == REG_PC) thumb_set_pc(uc, b);
            else uc->r[rd] = b;
        } else {
            /* BX (bit7=0) or BLX (bit7=1).  BLX must set LR for the return. */
            if (insn & 0x80) uc->r[REG_LR] = (pc + 2) | 1;
            uc->r[REG_PC] = b & ~1u;
            uc->cpsr = (uc->cpsr & ~CPSR_T) | ((b & 1) ? CPSR_T : 0);
        }
        if (uc->r[REG_PC] == pc) uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x5000) {
        /* LDR Rd, [PC, #imm8*4] */
        unsigned rd = (insn >> 8) & 7;
        uint32_t addr = ((pc + 4) & ~3u) + ((insn & 0xFF) * 4);
        uint32_t v = ld32(uc, addr);
        if (rd == REG_PC) thumb_set_pc_exchange(uc, v);
        else uc->r[rd] = v;
        if (uc->r[REG_PC] == pc) uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x6000) {
        /* Load/store with register offset */
        unsigned op = (insn >> 9) & 7;
        unsigned rm = (insn >> 6) & 7;
        unsigned rn = (insn >> 3) & 7;
        unsigned rd = insn & 7;
        uint32_t addr = uc->r[rn] + uc->r[rm];
        switch (op) {
        case 0: st32(uc, addr, uc->r[rd]); break;
        case 1: st16(uc, addr, (uint16_t)uc->r[rd]); break;
        case 2: st8(uc, addr, (uint8_t)uc->r[rd]); break;
        case 3: uc->r[rd] = (uint32_t)(int32_t)(int8_t)ld8(uc, addr); break;
        case 4: uc->r[rd] = ld32(uc, addr); break;
        case 5: uc->r[rd] = ld16(uc, addr); break;
        case 6: uc->r[rd] = ld8(uc, addr); break;
        default: uc->r[rd] = (uint32_t)(int32_t)(int16_t)ld16(uc, addr); break;
        }
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x7000) {
        /* LDR/STR word immediate */
        int l = (insn >> 11) & 1;
        unsigned rd = insn & 7;
        unsigned rn = (insn >> 3) & 7;
        uint32_t addr = uc->r[rn] + ((insn >> 6) & 0x1F) * 4;
        if (l) uc->r[rd] = ld32(uc, addr);
        else st32(uc, addr, uc->r[rd]);
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x8000) {
        /* LDRB/STRB immediate */
        int l = (insn >> 11) & 1;
        unsigned rd = insn & 7;
        unsigned rn = (insn >> 3) & 7;
        uint32_t addr = uc->r[rn] + ((insn >> 6) & 0x1F);
        if (l) uc->r[rd] = ld8(uc, addr);
        else st8(uc, addr, (uint8_t)uc->r[rd]);
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0x9000) {
        /* LDRH/STRH immediate */
        int l = (insn >> 11) & 1;
        unsigned rd = insn & 7;
        unsigned rn = (insn >> 3) & 7;
        uint32_t addr = uc->r[rn] + ((insn >> 6) & 0x1F) * 2;
        if (l) uc->r[rd] = ld16(uc, addr);
        else st16(uc, addr, (uint16_t)uc->r[rd]);
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0xA000) {
        /* LDR/STR SP-relative */
        int l = (insn >> 11) & 1;
        unsigned rd = (insn >> 8) & 7;
        uint32_t addr = uc->r[REG_SP] + ((insn & 0xFF) * 4);
        if (l) uc->r[rd] = ld32(uc, addr);
        else st32(uc, addr, uc->r[rd]);
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0xB000) {
        /* ADD Rd, PC/SP, #imm8*4 */
        unsigned rd = (insn >> 8) & 7;
        uint32_t imm = (insn & 0xFF) * 4;
        uint32_t base = (insn & 0x0800) ? uc->r[REG_SP] : ((pc + 4) & ~3u);
        uc->r[rd] = base + imm;
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0xC000) {
        if ((insn & 0xFF00) == 0xB000) {
            /* ADD/SUB SP, #imm7*4 */
            uint32_t imm = (insn & 0x7F) * 4;
            if (insn & 0x80) uc->r[REG_SP] -= imm;
            else uc->r[REG_SP] += imm;
            uc->r[REG_PC] = next;
            return;
        }
        if ((insn & 0xFE00) == 0xB400) {
            /* PUSH */
            uint32_t list = insn & 0xFF;
            int count = 0;
            for (int i = 0; i < 8; i++) if (list & (1u << i)) count++;
            if (insn & 0x100) count++;
            uint32_t sp = uc->r[REG_SP] - 4 * count;
            for (int i = 0; i < 8; i++) {
                if (list & (1u << i)) {
                    st32(uc, sp, uc->r[i]);
                    sp += 4;
                }
            }
            if (insn & 0x100) {
                st32(uc, sp, uc->r[REG_LR]);
                sp += 4;
            }
            uc->r[REG_SP] -= 4 * count;
            uc->r[REG_PC] = next;
            return;
        }
        if ((insn & 0xFE00) == 0xBC00) {
            /* POP */
            uint32_t list = insn & 0xFF;
            int count = 0;
            for (int i = 0; i < 8; i++) if (list & (1u << i)) count++;
            if (insn & 0x100) count++;
            uint32_t sp = uc->r[REG_SP];
            for (int i = 0; i < 8; i++) {
                if (list & (1u << i)) {
                    uc->r[i] = ld32(uc, sp);
                    sp += 4;
                }
            }
            uint32_t pcv = 0;
            if (insn & 0x100) {
                pcv = ld32(uc, sp);
                sp += 4;
            }
            uc->r[REG_SP] += 4 * count;
            if (insn & 0x100) thumb_set_pc_exchange(uc, pcv);
            else uc->r[REG_PC] = next;
            return;
        }
        uc->error = UC_ERR_INSN_INVALID;
        uc->stopped = 1;
        return;
    }

    if (insn < 0xD000) {
        /* LDMIA/STMIA */
        int l = (insn >> 11) & 1;
        unsigned rn = (insn >> 8) & 7;
        uint32_t list = insn & 0xFF;
        uint32_t addr = uc->r[rn];
        uint32_t base = addr;
        int count = 0;
        for (int i = 0; i < 8; i++) if (list & (1u << i)) count++;
        if (l) {
            for (int i = 0; i < 8; i++) {
                if (list & (1u << i)) {
                    uc->r[i] = ld32(uc, addr);
                    addr += 4;
                }
            }
        } else {
            for (int i = 0; i < 8; i++) {
                if (list & (1u << i)) {
                    st32(uc, addr, uc->r[i]);
                    addr += 4;
                }
            }
        }
        if (!(l && (list & (1u << rn)))) {
            uc->r[rn] = base + 4 * count;
        }
        uc->r[REG_PC] = next;
        return;
    }

    if (insn < 0xE000) {
        /* conditional branch / SWI */
        unsigned cond = (insn >> 8) & 0xF;
        if (cond == 0xF) {
            uc->error = UC_ERR_EXCEPTION;
            uc->stopped = 1;
            return;
        }
        if (cond == 0xE) {
            uc->error = UC_ERR_INSN_INVALID;
            uc->stopped = 1;
            return;
        }
        if (cond_ok(uc, cond)) {
            int32_t off = sign_extend32((insn & 0xFF) << 1, 9);
            thumb_branch(uc, pc + 4 + (uint32_t)off, 1);
        } else {
            uc->r[REG_PC] = next;
        }
        return;
    }

    if (insn < 0xF000) {
        /* unconditional branch */
        if ((insn & 0xF800) != 0xE000) {
            uc->error = UC_ERR_INSN_INVALID;
            uc->stopped = 1;
            return;
        }
        int32_t off = sign_extend32((insn & 0x7FF) << 1, 12);
        thumb_branch(uc, pc + 4 + (uint32_t)off, 1);
        return;
    }

    /* 32-bit BL / BLX pair. */
    {
        if ((insn & 0xF800) != 0xF000) {
            uc->error = UC_ERR_INSN_INVALID;
            uc->stopped = 1;
            return;
        }
        uint32_t second = ld16_fetch(uc, pc + 2);
        if (uc->error) return;
        if ((second & 0xF800) == 0xF800) {
            /* BL */
#ifdef ARM_CORE_DEBUG
            t32_add(insn, second, 1);
#endif
            uint32_t hi = insn & 0x7FF;
            uint32_t lo = second & 0x7FF;
            int32_t off = sign_extend32((hi << 11) | lo, 22) << 1;
            uc->r[REG_LR] = (pc + 4) | 1;
            thumb_branch(uc, pc + 4 + (uint32_t)off, 1);
        } else if ((second & 0xF800) == 0xE800) {
            /* BLX immediate: same 22-bit signed offset as BL, but the
             * target is word-aligned (the low bit is not encoded). */
#ifdef ARM_CORE_DEBUG
            t32_add(insn, second, 1);
#endif
            uint32_t hi = insn & 0x7FF;
            uint32_t lo = second & 0x7FF;
            int32_t off = sign_extend32((hi << 11) | lo, 22) << 1;
            uc->r[REG_LR] = (pc + 4) | 1;
            uc->r[REG_PC] = (pc + 4 + (uint32_t)off) & ~3u;
            uc->cpsr &= ~CPSR_T;
        } else {
#ifdef ARM_CORE_DEBUG
            t32_add(insn, second, 0);
#endif
            uc->error = UC_ERR_INSN_INVALID;
            uc->stopped = 1;
        }
    }
}

/* ------------------------------------------------------------------ public API */

uc_err uc_open(uc_arch arch, uc_mode mode, uc_engine **out) {
    if (!out) return UC_ERR_ARG;
    if (arch != UC_ARCH_ARM) return UC_ERR_ARCH;
    (void)mode;
#ifdef ARM_CORE_STATS
    if (!g_arm_stats_registered) {
        atexit(arm_stats_dump);
        g_arm_stats_registered = 1;
    }
#endif
    uc_engine *uc = (uc_engine *)calloc(1, sizeof(*uc));
    if (!uc) return UC_ERR_NOMEM;
    uc->cpsr = CPSR_MODE_USER;
    uc->spsr = CPSR_MODE_USER;
    uc->r[REG_PC] = 0;
    uc->r[REG_SP] = 0;
    uc->r[REG_LR] = 0;
    uc->error = UC_ERR_OK;
    *out = uc;
    return UC_ERR_OK;
}

uc_err uc_close(uc_engine *uc) {
    if (!uc) return UC_ERR_HANDLE;
#ifdef ARM_CORE_DEBUG
    t32_dump();
#endif
    for (int i = 0; i < uc->region_count; i++) {
        if (uc->regions[i].owned) free(uc->regions[i].ptr);
    }
    free(uc);
    return UC_ERR_OK;
}

uc_err uc_mem_map(uc_engine *uc, uint64_t address, size_t size,
                  uint32_t perms) {
    (void)perms;
    if (!uc) return UC_ERR_HANDLE;
    if (size == 0 || address > 0xFFFFFFFFull ||
        address + size > 0x100000000ull)
        return UC_ERR_ARG;
    if (uc->region_count >= MAX_REGIONS) return UC_ERR_NOMEM;
    uint8_t *p = (uint8_t *)calloc(1, size);
    if (!p) return UC_ERR_NOMEM;
    uc_region *r = &uc->regions[uc->region_count++];
    r->base = (uint32_t)address;
    r->size = (uint32_t)size;
    r->ptr = p;
    r->owned = 1;
    return UC_ERR_OK;
}

uc_err uc_mem_map_ptr(uc_engine *uc, uint64_t address, size_t size,
                      uint32_t perms, void *ptr) {
    (void)perms;
    if (!uc || !ptr) return UC_ERR_HANDLE;
    if (size == 0 || address > 0xFFFFFFFFull ||
        address + size > 0x100000000ull)
        return UC_ERR_ARG;
    if (uc->region_count >= MAX_REGIONS) return UC_ERR_NOMEM;
    uc_region *r = &uc->regions[uc->region_count++];
    r->base = (uint32_t)address;
    r->size = (uint32_t)size;
    r->ptr = (uint8_t *)ptr;
    r->owned = 0;
    return UC_ERR_OK;
}

uc_err uc_mem_read(uc_engine *uc, uint64_t address, void *bytes, size_t size) {
    if (!uc || (!bytes && size)) return UC_ERR_HANDLE;
    if (address > 0xFFFFFFFFull || address + size > 0x100000000ull)
        return UC_ERR_ARG;
    if (mem_read_raw(uc, (uint32_t)address, bytes, size) != 0) {
        mem_fault(uc, UC_MEM_READ_UNMAPPED, (uint32_t)address, (int)size);
        return uc->error;
    }
    return UC_ERR_OK;
}

uc_err uc_mem_write(uc_engine *uc, uint64_t address, const void *bytes,
                    size_t size) {
    if (!uc || (!bytes && size)) return UC_ERR_HANDLE;
    if (address > 0xFFFFFFFFull || address + size > 0x100000000ull)
        return UC_ERR_ARG;
    if (mem_write_raw(uc, (uint32_t)address, bytes, size) != 0) {
        mem_fault(uc, UC_MEM_WRITE_UNMAPPED, (uint32_t)address, (int)size);
        return uc->error;
    }
    return UC_ERR_OK;
}

uc_err uc_reg_read(uc_engine *uc, int regid, void *value) {
    if (!uc || !value) return UC_ERR_HANDLE;
    uint32_t *out = (uint32_t *)value;
    if (regid >= UC_ARM_REG_R0 && regid <= UC_ARM_REG_PC) {
        *out = uc->r[regid];
    } else if (regid == UC_ARM_REG_CPSR) {
        *out = uc->cpsr;
    } else if (regid == UC_ARM_REG_SPSR) {
        *out = uc->spsr;
    } else {
        return UC_ERR_ARG;
    }
    return UC_ERR_OK;
}

uc_err uc_reg_write(uc_engine *uc, int regid, const void *value) {
    if (!uc || !value) return UC_ERR_HANDLE;
    uint32_t v = *(const uint32_t *)value;
    if (regid >= UC_ARM_REG_R0 && regid <= UC_ARM_REG_PC) {
        if (regid == UC_ARM_REG_PC) {
            uc->r[REG_PC] = v & ~1u;
            uc->cpsr = (uc->cpsr & ~CPSR_T) | ((v & 1) ? CPSR_T : 0);
        } else {
            uc->r[regid] = v;
        }
    } else if (regid == UC_ARM_REG_CPSR) {
        uc->cpsr = v | CPSR_MODE_USER;
    } else if (regid == UC_ARM_REG_SPSR) {
        uc->spsr = v | CPSR_MODE_USER;
    } else {
        return UC_ERR_ARG;
    }
    return UC_ERR_OK;
}

uc_err uc_hook_add(uc_engine *uc, uc_hook *hh, int type, void *callback,
                   void *user_data, uint64_t begin, uint64_t end, ...) {
    if (!uc || !hh || !callback) return UC_ERR_HANDLE;
    if (uc->hook_count >= MAX_HOOKS) return UC_ERR_NOMEM;
    uc_hook_entry *h = &uc->hooks[uc->hook_count];
    h->type = type;
    h->begin = begin;
    h->end = end;
    h->callback = callback;
    h->user_data = user_data;
    *hh = (uc_hook)(uc->hook_count + 1);
    uc->hook_count++;
    return UC_ERR_OK;
}

uc_err uc_hook_del(uc_engine *uc, uc_hook hh) {
    if (!uc || hh == 0 || hh > (uc_hook)uc->hook_count) return UC_ERR_ARG;
    uc->hooks[hh - 1].type = 0;
    uc->hooks[hh - 1].callback = NULL;
    return UC_ERR_OK;
}

static int hook_code_match(uc_engine *uc, uint32_t pc) {
    int fired = 0;
    for (int i = 0; i < uc->hook_count; i++) {
        uc_hook_entry *h = &uc->hooks[i];
        if ((h->type & UC_HOOK_CODE) == 0 || !h->callback) continue;
        if (h->begin == 1 && h->end == 0) {
            /* Unicorn's "all addresses" convention. */
        } else if (pc < h->begin || pc > h->end) {
            continue;
        }
        uc_cb_hookcode_t cb = (uc_cb_hookcode_t)h->callback;
        cb(uc, pc, 4, h->user_data);
        fired = 1;
    }
    return fired;
}

#ifdef ARM_CORE_DEBUG
static uint32_t g_ring_pc[64];
static uint8_t g_ring_t[64];
static unsigned g_ring_pos;
static unsigned g_ring_cnt;

static void ring_add(uint32_t pc, int t) {
    g_ring_pc[g_ring_pos] = pc;
    g_ring_t[g_ring_pos] = (uint8_t)t;
    g_ring_pos = (g_ring_pos + 1) & 63u;
    if (g_ring_cnt < 64) g_ring_cnt++;
}

static void ring_dump(const char *why, uint32_t r0, uint32_t lr, uint32_t sp) {
    unsigned start = (g_ring_pos + 64 - g_ring_cnt) & 63u;
    fprintf(stderr, "[ring] %s count=%u r0=%08x lr=%08x sp=%08x\n",
            why, g_ring_cnt, r0, lr, sp);
    for (unsigned i = 0; i < g_ring_cnt; i++) {
        unsigned k = (start + i) & 63u;
        fprintf(stderr, "%s%08x", (i % 8) ? " " : "  ", g_ring_pc[k]);
        if (g_ring_t[k]) fputc('t', stderr);
        if ((i % 8) == 7) fputc('\n', stderr);
    }
    if (g_ring_cnt % 8) fputc('\n', stderr);
    fflush(stderr);
}
#endif

uc_err uc_emu_start(uc_engine *uc, uint64_t begin, uint64_t until,
                    uint64_t timeout, size_t count) {
    (void)timeout;
    if (!uc) return UC_ERR_HANDLE;

    uc->error = UC_ERR_OK;
    uc->stopped = 0;
    uc->instruction_count = 0;
    uc->r[REG_PC] = (uint32_t)(begin & ~1ull);
    uc->cpsr = (uc->cpsr & ~CPSR_T) | ((begin & 1) ? CPSR_T : 0);

    uint32_t until_addr = (uint32_t)(until & ~1ull);

    size_t executed = 0;
#ifdef MRP_TRACE_PC
    static FILE *pc_fp;
    static unsigned long pc_n;
    static FILE *sp_fp;
    static int sp_on = -1;
    if (!pc_fp) pc_fp = fopen("trace_pc_armcore.bin", "wb");
    if (sp_on < 0) sp_on = getenv("MRP_TRACE_SP") != NULL;
    if (sp_on && !sp_fp) sp_fp = fopen("trace_sp_armcore.bin", "wb");
#endif
#ifdef MRP_TRACE
    static FILE *trace_fp;
    static unsigned long trace_n;
    if (!trace_fp) trace_fp = fopen("trace_armcore.txt", "w");
#endif
    while (!uc->stopped) {
        uint32_t pc = uc->r[REG_PC];
#ifdef ARM_CORE_DEBUG
        ring_add(pc, get_t(uc));
#endif
#ifdef ARM_CORE_DEBUG
        if (pc >= 0x91C30u && pc <= 0x91C40u) {
            fprintf(stderr, "[loop] pc=%08x lr=%08x sp=%08x\n", pc, uc->r[REG_LR], uc->r[REG_SP]);
            fflush(stderr);
        }
#endif
        if (until != 0 && pc == until_addr) {
#ifdef ARM_CORE_DEBUG
            if (getenv("ARM_CORE_RING"))
                ring_dump("until", uc->r[0], uc->r[14], uc->r[13]);
#endif
            break;
        }
        if (count != 0 && executed >= count) break;

#ifdef MRP_TRACE_PC
        if (sp_fp) {
            uint32_t rec[3];
            rec[0] = pc;
            rec[1] = uc->r[REG_SP];
            rec[2] = uc->r[REG_LR];
            fwrite(rec, sizeof(rec), 1, sp_fp);
        }
        if (pc_fp) {
            if (pc_n++ >= 16000000) {
                fflush(pc_fp);
                fclose(pc_fp);
                pc_fp = NULL;
                uc->stopped = 1;
                break;
            } else {
                uint32_t a = pc;
                fwrite(&a, 4, 1, pc_fp);
            }
        }
#endif

#ifdef MRP_TRACE
        if (trace_fp && ((pc >= 0x83000 && pc < 0x84000) ||
                         (pc >= 0x87000 && pc < 0x87200) ||
                         (pc >= 0x91C00 && pc < 0x91C60) ||
                         (pc >= 0xA0390 && pc < 0xA04F0) ||
                         (pc >= 0xAD400 && pc < 0xAD800) ||
                         (pc >= 0xAC100 && pc < 0xAC120))) {
            if (trace_n++ >= 100000) {
                fclose(trace_fp);
                trace_fp = NULL;
            } else {
                fprintf(trace_fp, "%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %01x\n",
                        pc, uc->r[0], uc->r[1], uc->r[2], uc->r[3],
                        uc->r[4], uc->r[5], uc->r[6], uc->r[7], uc->r[8],
                        uc->r[12], uc->r[REG_SP], uc->r[REG_LR],
                        (uc->cpsr >> 28) & 0xF);
                if (pc == 0x91C48u) {
                    uint8_t buf[64];
                    mem_read_raw(uc, uc->r[0], buf, sizeof(buf));
                    fprintf(trace_fp, "DST %08x", uc->r[0]);
                    for (int i = 0; i < 64; i++) fprintf(trace_fp, " %02x", buf[i]);
                    fprintf(trace_fp, "\n");
                    mem_read_raw(uc, uc->r[1], buf, sizeof(buf));
                    fprintf(trace_fp, "SRC %08x", uc->r[1]);
                    for (int i = 0; i < 64; i++) fprintf(trace_fp, " %02x", buf[i]);
                    fprintf(trace_fp, "\n");
                }
            }
        }
#endif

        if (uc->hook_count) {
            uint32_t before = pc;
            hook_code_match(uc, pc);
            if (uc->stopped) break;
            if (uc->r[REG_PC] != before) {
                executed++;
                uc->instruction_count++;
                continue;
            }
        }

        if (get_t(uc)) {
            thumb_execute(uc, pc);
        } else {
            arm_execute(uc, pc);
        }

#ifdef ARM_CORE_DEBUG
        if (uc->error == UC_ERR_INSN_INVALID) {
            uint32_t insn = get_t(uc) ? (uint32_t)ld16_fetch(uc, pc)
                                      : ld32_fetch(uc, pc);
            fprintf(stderr, "[invalid] pc=%08x insn=%08x t=%d r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x sp=%08x\n",
                    pc, insn, get_t(uc), uc->r[0], uc->r[1], uc->r[2], uc->r[3],
                    uc->r[14], uc->r[13]);
            fflush(stderr);
        }
#endif

        executed++;
        uc->instruction_count++;
#ifdef ARM_CORE_STATS
        g_arm_instructions++;
#endif
        if (uc->error != UC_ERR_OK) {
#ifdef ARM_CORE_DEBUG
            ring_dump("error", uc->r[0], uc->r[14], uc->r[13]);
#endif
            break;
        }
    }

    return uc->error;
}

uc_err uc_emu_stop(uc_engine *uc) {
    if (!uc) return UC_ERR_HANDLE;
    uc->stopped = 1;
    return UC_ERR_OK;
}

const char *uc_strerror(uc_err code) {
    switch (code) {
    case UC_ERR_OK: return "OK";
    case UC_ERR_NOMEM: return "Out of memory";
    case UC_ERR_ARCH: return "Unsupported architecture";
    case UC_ERR_HANDLE: return "Invalid handle";
    case UC_ERR_MODE: return "Invalid mode";
    case UC_ERR_VERSION: return "Unsupported version";
    case UC_ERR_READ_UNMAPPED: return "Invalid memory read (unmapped)";
    case UC_ERR_WRITE_UNMAPPED: return "Invalid memory write (unmapped)";
    case UC_ERR_FETCH_UNMAPPED: return "Invalid memory fetch (unmapped)";
    case UC_ERR_HOOK: return "Invalid hook type";
    case UC_ERR_INSN_INVALID: return "Invalid instruction";
    case UC_ERR_MAP: return "Invalid memory mapping";
    case UC_ERR_WRITE_PROT: return "Write to protected memory";
    case UC_ERR_READ_PROT: return "Read from protected memory";
    case UC_ERR_FETCH_PROT: return "Fetch from protected memory";
    case UC_ERR_ARG: return "Invalid argument";
    default: return "Unknown error";
    }
}
