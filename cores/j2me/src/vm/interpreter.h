#ifndef J2ME_VM_INTERPRETER_H
#define J2ME_VM_INTERPRETER_H

#include "classfile/classfile.h"
#include "vm/value.h"
#include "vm/vm.h"

#include <stdint.h>

typedef enum SmInterpStatus {
    SM_INTERP_OK = 0,
    SM_INTERP_NO_CODE,
    SM_INTERP_BAD_CODE,
    SM_INTERP_STACK,
    SM_INTERP_UNSUPPORTED,
    SM_INTERP_DIV_ZERO,
    SM_INTERP_ALLOC,
    SM_INTERP_ARGUMENT,
    SM_INTERP_HEAP,
    SM_INTERP_DEPTH,
    SM_INTERP_NATIVE,
    SM_INTERP_EXCEPTION,
    SM_INTERP_STOPPED
} SmInterpStatus;

typedef struct SmInterpResult {
    SmInterpStatus status;
    SmValue value;
    uint32_t pc;
    char message[160];
} SmInterpResult;

/* Executes one method.  args/arg_count are JVM slots (long/double occupy two
 * slots, the second being SM_VALUE_VOID), matching SmFrame.  The current
 * instruction subset is deliberate: constants, integer/ref load-store,
 * integer/long/float/double arithmetic, branches, switches, wide locals,
 * returns, static/special/virtual/interface calls, fields, arrays, type
 * checks, and <clinit> initialization.
 * Methods without Code dispatch to
 * the native registry.  Unsupported opcodes fail with a precise pc instead of
 * guessing. */
SmInterpResult sm_interpret(SmVm *vm, const CfClass *clazz,
                            uint16_t method_index, const SmValue *args,
                            int arg_count);
SmInterpResult sm_ensure_class_initialized(SmVm *vm, const CfClass *clazz);
const char *sm_interp_status_name(SmInterpStatus status);

#endif
