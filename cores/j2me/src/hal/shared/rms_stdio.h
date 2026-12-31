#ifndef J2ME_HAL_STDIO_RMS_H
#define J2ME_HAL_STDIO_RMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/rms.h"

/* Hosted stdio RMS (Windows/Linux; Android app-private dirs).  The VM only
 * sees the SmRmsLoadFn/SmRmsSaveFn callbacks; the device port can provide its
 * own implementation over FATFS/SD. */
typedef struct SmStdioRms SmStdioRms;

SmStdioRms *sm_stdio_rms_create(void);
SmStdioRms *sm_stdio_rms_create_at(const char *root);
void sm_stdio_rms_destroy(SmStdioRms *rms);

bool sm_stdio_rms_load(void *user, const char *name, uint8_t **data,
                      size_t *size);
bool sm_stdio_rms_save(void *user, const char *name, const uint8_t *data,
                      size_t size);
SmRmsDeleteResult sm_stdio_rms_delete(void *user, const char *name);
bool sm_stdio_rms_list(void *user, bool (*visit)(void *ctx, const char *name),
                      void *ctx);

#endif
