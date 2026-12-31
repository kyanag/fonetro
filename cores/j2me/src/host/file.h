#ifndef J2ME_HOST_FILE_H
#define J2ME_HOST_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reads a whole file into a malloc'ed buffer.  Returns NULL on failure and
 * writes a short diagnostic to errbuf.  The caller owns the result. */
uint8_t *sm_file_read(const char *path, size_t *out_size,
                      char *errbuf, size_t errcap);
void sm_file_free(void *data);

/* Writes a whole file.  Returns false with an ASCII diagnostic on error. */
bool sm_file_write(const char *path, const void *data, size_t size,
                   char *errbuf, size_t errcap);

/* Writes data to temp_path, flushes it, then atomically replaces path.  The
 * caller supplies the temporary path in the same directory as path. */
bool sm_file_write_atomic(const char *path, const char *temp_path,
                          const void *data, size_t size, char *errbuf,
                          size_t errcap);

#endif
