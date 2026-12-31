#ifndef J2ME_HAL_STDIO_FS_H
#define J2ME_HAL_STDIO_FS_H

#include "hal/fs.h"

/* Hosted stdio storage backend (Windows/Linux; app-private dirs on Android).
 * Fills the vtable in *fs; no allocation.  The device build supplies its own
 * SmHalFs (FATFS/SD or SAF) instead.
 *
 * sm_stdio_fs_init() reads SHARME_FILES_ROOT (or the per-user default).
 * sm_stdio_fs_init_at() pins the sandbox root explicitly; the shell owns that
 * directory and must keep it alive for the lifetime of the SmHalFs. */
void sm_stdio_fs_init(SmHalFs *fs);
void sm_stdio_fs_init_at(SmHalFs *fs, const char *root);

#endif
