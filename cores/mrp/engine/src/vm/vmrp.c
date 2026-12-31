#include "./header/vmrp.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "./header/bridge.h"
#include "./header/fileLib.h"
#include "./header/memory.h"
#include "./header/utils.h"
#include "./header/debug.h"
#include "./header/alloc_trace.h"
#include "pal.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

static uint8_t *mrpMem;  // 模拟器的全部内存
static uint8_t *lowMem;  // 低地址零页：有�?MRP 会探�?0..CODE_ADDRESS
static uc_engine *uc = NULL;

// 返回的内存禁止free
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
void *getMrpMemPtr(uint32_t addr) {
    return mrpMem + (addr - START_ADDRESS);
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
uint32_t toMrpMemAddr(void *ptr) {
    return ((uint8_t *)ptr - mrpMem) + START_ADDRESS;
}

#ifdef DEBUG
static void hook_block(uc_engine *uc, uint64_t address, uint32_t size, void *user_data) {
    printf(">>> Tracing basic block at 0x%" PRIx64 ", block size = 0x%x\n", address, size);
}
static void hook_mem_valid(uc_engine *uc, uc_mem_type type, uint64_t address, int size, int64_t value, void *user_data) {
    printf(">>> Tracing mem_valid mem_type:%s at 0x%" PRIx64 ", size:0x%x, value:0x%" PRIx64 "\n",
           memTypeStr(type), address, size, value);
    if (type == UC_MEM_READ && size <= 4) {
        uint32_t v, pc;
        uc_mem_read(uc, address, &v, size);
        uc_reg_read(uc, UC_ARM_REG_PC, &pc);
        printf("PC:0x%X,read:0x%X\n", pc, v);
    }
}

#endif

static bool hook_mem_invalid(uc_engine *uc, uc_mem_type type, uint64_t address, int size, int64_t value, void *user_data) {
    printf(">>> Tracing mem_invalid mem_type:%s at 0x%" PRIx64 ", size:0x%x, value:0x%" PRIx64 "\n",
           memTypeStr(type), address, size, value);
    dumpREG(uc);
    return false;
}

#ifdef MRP_TRACE
static FILE *g_trace_fp;
static unsigned long g_trace_n;
static void trace_code(uc_engine *uc, uint64_t address, uint32_t size,
                       void *user_data) {
    (void)size; (void)user_data;
    uint32_t a = (uint32_t)address;
    if (!((a >= 0x83000 && a < 0x84000) ||
          (a >= 0x87000 && a < 0x87200) ||
          (a >= 0x91C00 && a < 0x91C60) ||
          (a >= 0xA0390 && a < 0xA04F0) ||
          (a >= 0xAD400 && a < 0xAD800) ||
          (a >= 0xAC100 && a < 0xAC120))) {
        return;
    }
    if (!g_trace_fp) {
        g_trace_fp = fopen("trace_unicorn.txt", "w");
        if (!g_trace_fp) return;
    }
    if (g_trace_n++ >= 100000) {
        fclose(g_trace_fp);
        g_trace_fp = NULL;
        return;
    }
    uint32_t r0, r1, r2, r3, sp, lr, cpsr;
    uint32_t r4, r5, r6, r7, r8, r12;
    uc_reg_read(uc, UC_ARM_REG_R0, &r0);
    uc_reg_read(uc, UC_ARM_REG_R1, &r1);
    uc_reg_read(uc, UC_ARM_REG_R2, &r2);
    uc_reg_read(uc, UC_ARM_REG_R3, &r3);
    uc_reg_read(uc, UC_ARM_REG_R4, &r4);
    uc_reg_read(uc, UC_ARM_REG_R5, &r5);
    uc_reg_read(uc, UC_ARM_REG_R6, &r6);
    uc_reg_read(uc, UC_ARM_REG_R7, &r7);
    uc_reg_read(uc, UC_ARM_REG_R8, &r8);
    uc_reg_read(uc, UC_ARM_REG_R12, &r12);
    uc_reg_read(uc, UC_ARM_REG_SP, &sp);
    uc_reg_read(uc, UC_ARM_REG_LR, &lr);
    uc_reg_read(uc, UC_ARM_REG_CPSR, &cpsr);
    fprintf(g_trace_fp, "%08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %01x\n",
            (uint32_t)address, r0, r1, r2, r3, r4, r5, r6, r7, r8, r12, sp, lr,
            (cpsr >> 28) & 0xF);
    if ((uint32_t)address == 0x91C48u) {
        uint8_t buf[64];
        uc_mem_read(uc, r0, buf, sizeof(buf));
        fprintf(g_trace_fp, "DST %08x", r0);
        for (int i = 0; i < 64; i++) fprintf(g_trace_fp, " %02x", buf[i]);
        fprintf(g_trace_fp, "\n");
        uc_mem_read(uc, r1, buf, sizeof(buf));
        fprintf(g_trace_fp, "SRC %08x", r1);
        for (int i = 0; i < 64; i++) fprintf(g_trace_fp, " %02x", buf[i]);
        fprintf(g_trace_fp, "\n");
    }
}
#endif

#ifdef MRP_TRACE_PC
static FILE *g_pc_fp;
static unsigned long g_pc_n;
static FILE *g_sp_fp;
static int g_sp_on = -1;
static void trace_pc(uc_engine *uc, uint64_t address, uint32_t size,
                     void *user_data) {
    (void)size; (void)user_data;
    if (!g_pc_fp) {
        g_pc_fp = fopen("trace_pc_unicorn.bin", "wb");
        if (!g_pc_fp) return;
    }
    if (g_sp_on < 0) g_sp_on = getenv("MRP_TRACE_SP") != NULL;
    if (g_sp_on) {
        if (!g_sp_fp) g_sp_fp = fopen("trace_sp_unicorn.bin", "wb");
        if (g_sp_fp) {
            uint32_t rec[3];
            rec[0] = (uint32_t)address;
            uc_reg_read(uc, UC_ARM_REG_SP, &rec[1]);
            uc_reg_read(uc, UC_ARM_REG_LR, &rec[2]);
            fwrite(rec, sizeof(rec), 1, g_sp_fp);
        }
    }
    if (g_pc_n++ >= 16000000) {
        fflush(g_pc_fp);
        fclose(g_pc_fp);
        g_pc_fp = NULL;
        if (g_sp_fp) { fflush(g_sp_fp); fclose(g_sp_fp); g_sp_fp = NULL; }
        uc_emu_stop(uc);
        return;
    }
    uint32_t a = (uint32_t)address;
    fwrite(&a, 4, 1, g_pc_fp);
}
#endif

#ifdef ARM_CORE_DEBUG
static FILE *g_watch_fp;
static void watch_mem(uc_engine *uc, uc_mem_type type, uint64_t address,
                      int size, int64_t value, void *user_data) {
    (void)type; (void)user_data;
    if (!g_watch_fp) g_watch_fp = fopen("watch_unicorn.txt", "w");
    if (!g_watch_fp) return;
    uint32_t pc;
    uc_reg_read(uc, UC_ARM_REG_PC, &pc);
    fprintf(g_watch_fp, "pc=%08x addr=%08x val=%08llx size=%d\n", pc,
            (uint32_t)address, (unsigned long long)value, size);
}
#endif

#ifdef ARM_CORE_DEBUG
static void probe_code(uc_engine *uc, uint64_t address, uint32_t size,
                       void *user_data) {
    (void)size; (void)user_data;
    uint32_t r0, r1, r2, r3, r6, lr, sp, cpsr;
    uc_reg_read(uc, UC_ARM_REG_R0, &r0);
    uc_reg_read(uc, UC_ARM_REG_R1, &r1);
    uc_reg_read(uc, UC_ARM_REG_R2, &r2);
    uc_reg_read(uc, UC_ARM_REG_R3, &r3);
    uc_reg_read(uc, UC_ARM_REG_R6, &r6);
    uc_reg_read(uc, UC_ARM_REG_LR, &lr);
    uc_reg_read(uc, UC_ARM_REG_SP, &sp);
    uc_reg_read(uc, UC_ARM_REG_CPSR, &cpsr);
    if ((uint32_t)address == 0x97754u || (uint32_t)address == 0x97758u) {
        static unsigned n97754;
        fprintf(stderr, "[p97754] pc=%08x n=%u r0=%08x r1=%08x flags=%01x\n",
                (uint32_t)address, n97754++, r0, r1, (cpsr >> 28) & 0xF);
        fflush(stderr);
    }
    if ((uint32_t)address == 0x9775Cu) {
        static unsigned n9775c;
        uint32_t r4, r5, r7, r8, r9, r10, r11, r12;
        uc_reg_read(uc, UC_ARM_REG_R4, &r4);
        uc_reg_read(uc, UC_ARM_REG_R5, &r5);
        uc_reg_read(uc, UC_ARM_REG_R7, &r7);
        uc_reg_read(uc, UC_ARM_REG_R8, &r8);
        uc_reg_read(uc, UC_ARM_REG_R9, &r9);
        uc_reg_read(uc, UC_ARM_REG_R10, &r10);
        uc_reg_read(uc, UC_ARM_REG_R11, &r11);
        uc_reg_read(uc, UC_ARM_REG_R12, &r12);
        fprintf(stderr, "[p9775c] n=%u r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x sp=%08x lr=%08x flags=%01x mem:",
                n9775c++, r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12,
                sp, lr, (cpsr >> 28) & 0xF);
        {
            uint32_t m[16];
            if (uc_mem_read(uc, r4, m, sizeof(m)) == 0)
                for (int i = 0; i < 16; i++) fprintf(stderr, " %08x", m[i]);
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    if ((uint32_t)address == 0xA16CCu) {
        fprintf(stderr, "[alloc] size=%08x lr=%08x\n", r0, lr);
    }
    if ((uint32_t)address == 0xA1788u || (uint32_t)address == 0xA17E0u) {
        uint32_t caller = 0;
        uc_mem_read(uc, sp + 12, &caller, 4);
        fprintf(stderr, "[allocret] ptr=%08x lr=%08x caller=%08x\n", r0, lr, caller);
    }
    if ((uint32_t)address == 0xA17FCu) {
        uint32_t caller = 0;
        uc_mem_read(uc, sp + 12, &caller, 4);
        fprintf(stderr, "[allocfail] lr=%08x caller=%08x\n", lr, caller);
    }
    fprintf(stderr, "[probe] pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x r6=%08x lr=%08x sp=%08x flags=%01x",
            (uint32_t)address, r0, r1, r2, r3, r6, lr, sp, (cpsr >> 28) & 0xF);
    if ((uint32_t)address == 0x87058u) {
        uint8_t buf[16];
        uc_mem_read(uc, r0, buf, sizeof(buf));
        fprintf(stderr, " src:");
        for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", buf[i]);
    }
    if ((uint32_t)address == 0x8D858u) {
        uint8_t buf[16];
        uc_mem_read(uc, r0 - 8, buf, sizeof(buf));
        fprintf(stderr, " mem:");
        for (int i = 0; i < 16; i++) fprintf(stderr, " %02x", buf[i]);
    }
    if ((uint32_t)address == 0xA16CCu && lr == 0x8D460u) {
        uint32_t pool[16];
        uc_mem_read(uc, 0x282AC4u, pool, sizeof(pool));
        fprintf(stderr, " pool:");
        for (int i = 0; i < 16; i++) fprintf(stderr, " %08x", pool[i]);
    }
    fprintf(stderr, "\n");
    fflush(stderr);
}
#endif

int freeVmrp(uc_engine *uc) {
    alloc_trace_close();
#ifdef ARM_CORE_DEBUG
    if (g_watch_fp) { fclose(g_watch_fp); g_watch_fp = NULL; }
#endif
#ifdef MRP_TRACE
    if (g_trace_fp) { fclose(g_trace_fp); g_trace_fp = NULL; }
#endif
#ifdef MRP_TRACE_PC
    if (g_pc_fp) { fclose(g_pc_fp); g_pc_fp = NULL; }
#endif
    pal_free(mrpMem);
    if (lowMem) {
        pal_free(lowMem);
        lowMem = NULL;
    }
    uc_close(uc);
    return 0;
}

uc_engine *initVmrp() {
    uc_err err;
    uc_hook trace;

    err = uc_open(UC_ARCH_ARM, UC_MODE_ARM, &uc);
    if (err) {
        printf("Failed on uc_open() with error returned: %u (%s)\n", err, uc_strerror(err));
        return NULL;
    }

    mrpMem = (uint8_t *)pal_alloc(TOTAL_MEMORY, 4096);
    if (!mrpMem) {
        printf("mrpMem alloc failed\n");
        return NULL;
    }
    memset(mrpMem, 0, TOTAL_MEMORY);
    // unicorn存在BUG，UC_HOOK_MEM_INVALID只能拦截第一次UC_MEM_FETCH_PROT，所以干脆设置成可执行，统一在UC_HOOK_CODE事件中处�?
    err = uc_mem_map_ptr(uc, START_ADDRESS, TOTAL_MEMORY, UC_PROT_ALL, mrpMem);
    if (err) {
        printf("Failed mem map: %u (%s)\n", err, uc_strerror(err));
        goto end;
    }

    // 兼容性：某些 MRP 会读�?0..CODE_ADDRESS 的内存（vmrp README 也提到过）�?
    // 单独映射一块零页，不参与仿真地址空间的指针换算�?
    // 64 KB 足够覆盖常见的低地址探测；如需更大可改�?CODE_ADDRESS�?
    uint32_t lowSize = CODE_ADDRESS;
    lowMem = (uint8_t *)pal_alloc(lowSize, 4096);
    if (lowMem) {
        memset(lowMem, 0, lowSize);
        err = uc_mem_map_ptr(uc, 0, lowSize, UC_PROT_ALL, lowMem);
        if (err) {
            printf("Failed low mem map: %u (%s)\n", err, uc_strerror(err));
            // 不是致命错误，继�?
            pal_free(lowMem);
            lowMem = NULL;
        }
    }

    initMemoryManager(MEMORY_MANAGER_ADDRESS, MEMORY_MANAGER_SIZE);

    err = bridge_init(uc);
    if (err) {
        printf("Failed bridge_init(): %u (%s)\n", err, uc_strerror(err));
        goto end;
    }

#if 0 
    // 一些游戏检测内存时会去读写0-CODE_ADDRESS地址的�? 不清楚为什么要这样做，如果这块内存没有映射到unicorn会因为无效的内存访问导致程序退�?
    // 映射一块内存后那些无法运行的游戏就能打开了，没有深入去研究，先记录在这里
    char *ppp = malloc(CODE_ADDRESS);
    // memset(ppp, 0xFF, CODE_ADDRESS);
    memset(ppp, 0, CODE_ADDRESS);
    uc_mem_map_ptr(uc, 0, CODE_ADDRESS, UC_PROT_ALL, ppp);

    // uc_mem_map(uc, 0, CODE_ADDRESS, UC_PROT_ALL);
    // uc_hook_add(uc, &trace, UC_HOOK_MEM_VALID, hook_mem_valid, NULL, 0, CODE_ADDRESS);
#endif

#ifdef DEBUG
    uc_hook_add(uc, &trace, UC_HOOK_BLOCK, hook_block, NULL, 1, 0);
    uc_hook_add(uc, &trace, UC_HOOK_MEM_VALID, hook_mem_valid, NULL, 1, 0);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, hook_code_debug, NULL, 1, 0);
#endif
    uc_hook_add(uc, &trace, UC_HOOK_MEM_INVALID, hook_mem_invalid, NULL, 1, 0, 0);

#ifdef MRP_TRACE
    uc_hook_add(uc, &trace, UC_HOOK_CODE, trace_code, NULL, 1, 0);
#endif
#ifdef ARM_CORE_DEBUG
    uc_hook_add(uc, &trace, UC_HOOK_MEM_WRITE, watch_mem, NULL,
                0x27FE00, 0x27FEFF);
    uc_hook_add(uc, &trace, UC_HOOK_MEM_WRITE, watch_mem, NULL,
                0x282B00, 0x282BFF);
    uc_hook_add(uc, &trace, UC_HOOK_MEM_WRITE, watch_mem, NULL,
                0x282AC0, 0x282AFF);
    uc_hook_add(uc, &trace, UC_HOOK_MEM_WRITE, watch_mem, NULL,
                0x280000, 0x282ABF);
    uc_hook_add(uc, &trace, UC_HOOK_MEM_WRITE, watch_mem, NULL,
                0x2ADC00, 0x2B0AFF);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x87058, 0x87058);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x87104, 0x87104);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x87194, 0x87194);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x871B4, 0x871B4);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x91C38, 0x91C38);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x91C3C, 0x91C3C);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x8D850, 0x8D850);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x8D858, 0x8D858);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x8D864, 0x8D864);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0xA16CC, 0xA16CC);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0xA1788, 0xA1788);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0xA17E0, 0xA17E0);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0xA17FC, 0xA17FC);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x9775C, 0x9775C);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x97754, 0x97754);
    uc_hook_add(uc, &trace, UC_HOOK_CODE, probe_code, NULL, 0x97758, 0x97758);
#endif
#ifdef MRP_TRACE_PC
    uc_hook_add(uc, &trace, UC_HOOK_CODE, trace_pc, NULL, 1, 0);
#endif

    // 设置�?
    uint32_t value = STACK_ADDRESS + STACK_SIZE;  // 满递减
    uc_reg_write(uc, UC_ARM_REG_SP, &value);

    return uc;
end:
    uc_close(uc);
    return NULL;
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
int32_t c_event(int32_t code, int32_t p1, int32_t p2) {
    if (uc) {
        return bridge_dsm_mr_event(uc, code, p1, p2);
    }
    return MR_FAILED;
}
#endif

int32_t event(int32_t code, int32_t p1, int32_t p2) {
    if (uc) {
        return bridge_dsm_mr_event(uc, code, p1, p2);
    }
    return MR_FAILED;
}

int32_t timer() {
    if (uc) {
        return bridge_dsm_mr_timer(uc);
    }
    return MR_FAILED;
}

int32_t loadCode() {
    char *filename = "cfunction.ext";
    int32_t len = my_getLen(filename);
    if (len <= 0 || len > CODE_SIZE) {
        fprintf(stderr, "[loadCode] bad length %d\n", len);
        return MR_FAILED;
    }
    char *buf = readFile(filename);
    if (buf == NULL) {
        return MR_FAILED;
    }
    uc_mem_write(uc, CODE_ADDRESS, buf, len);
    free(buf);
    return MR_SUCCESS;
}

int startVmrp() {
    uc = initVmrp();
    if (uc == NULL) {
        printf("initVmrp() fail.\n");
        return MR_FAILED;
    }

    if (loadCode() == MR_FAILED) {
        printf("loadCode fail.\n");
        return MR_FAILED;
    }
    bridge_ext_init(uc);

    if (bridge_dsm_init(uc) == MR_SUCCESS) {
        printf("bridge_dsm_init success\n");
        dumpREG(uc);

        char *filename = "dsm_gm.mrp";
        // char *filename = "winmine.mrp";
        char *extName = "start.mr";
        // char *extName = "cfunction.ext";

        uint32_t ret = bridge_dsm_mr_start_dsm(uc, filename, extName, NULL);
        printf("bridge_dsm_mr_start_dsm('%s','%s',NULL): 0x%X\n", filename, extName, ret);
    }
    return MR_SUCCESS;
}
