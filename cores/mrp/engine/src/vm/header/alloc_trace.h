#ifndef __MRP_ALLOC_TRACE_H__
#define __MRP_ALLOC_TRACE_H__

#include "utils.h"

/* Optional runtime trace for the "Mem-S" allocator bundled in some MRP
 * cfunction.ext images (seen in g04 / g09). Enable with MRP_ALLOC_TRACE=<file>.
 * Call alloc_trace_on_log() for guest log lines; the trace installs its hooks
 * when the inner ext image location is reported and shuts down on close. */
void alloc_trace_on_log(uc_engine *uc, const char *msg);
void alloc_trace_close(void);

#endif
