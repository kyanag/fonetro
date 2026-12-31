#ifndef J2ME_HOST_JAR_H
#define J2ME_HOST_JAR_H

#include "common/zip.h"
#include "hal/fs.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SmJar {
    SmZip zip;
    uint8_t *data;
    size_t size;
} SmJar;

bool sm_jar_open(SmJar *jar, const char *path, char *errbuf, size_t errcap);
/* Device ports use their mounted filesystem backend instead of stdio.  The
 * caller owns `fs` and must keep it alive until sm_jar_close(). */
bool sm_jar_open_with_fs(SmJar *jar, SmHalFs *fs, const char *path,
                         char *errbuf, size_t errcap);
void sm_jar_close(SmJar *jar);
bool sm_jar_read_class(void *user, const uint8_t *name, uint16_t name_length,
                       uint8_t **data, size_t *size, char *errbuf,
                       size_t errcap);
bool sm_jar_read_entry(SmJar *jar, const char *name, uint8_t **data,
                       size_t *size, char *errbuf, size_t errcap);
bool sm_jar_read_resource(void *user, const char *name, uint8_t **data,
                          size_t *size, char *errbuf, size_t errcap);

#endif
