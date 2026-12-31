#ifndef J2ME_HAL_RMS_H
#define J2ME_HAL_RMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/shared/rms_name.h"

/* Storage seam for javax.microedition.rms.RecordStore.  The VM keeps record
 * objects in memory and asks the host/device backend to load, save, list and
 * delete the SMR1/SMR2 blobs. */
typedef bool (*SmRmsLoadFn)(void *user, const char *name, uint8_t **data,
                            size_t *size);
typedef bool (*SmRmsSaveFn)(void *user, const char *name,
                            const uint8_t *data, size_t size);
typedef enum SmRmsDeleteResult {
    SM_RMS_DELETE_OK = 0,
    SM_RMS_DELETE_NOT_FOUND,
    SM_RMS_DELETE_ERROR
} SmRmsDeleteResult;
typedef SmRmsDeleteResult (*SmRmsDeleteFn)(void *user, const char *name);
/* Visits every persisted store name.  Returning false from the visitor aborts
 * the scan; the callback returns false in that case. */
typedef bool (*SmRmsListFn)(void *user,
                            bool (*visit)(void *ctx, const char *name),
                            void *ctx);

#endif
