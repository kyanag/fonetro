#include "host/jar.h"

#include "host/file.h"
#include "hal/shared/fs_stdio.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* PC keeps the whole-file jar model, but reads it through the same SmHalBlob
 * seam the device backends will use.  A future streaming implementation can
 * change this helper without touching the zip reader. */
static uint8_t *read_blob_all(SmHalFs *fs, const char *path, size_t *out_size,
                              char *errbuf, size_t errcap)
{
    if (fs == NULL || fs->open_read == NULL) {
        (void)snprintf(errbuf, errcap, "jar: filesystem backend unavailable");
        return NULL;
    }
    SmHalBlob blob;
    if (!fs->open_read(fs->ctx, path, &blob, errbuf, errcap)) {
        return NULL;
    }
    if (blob.size > (uint64_t)SIZE_MAX) {
        (void)snprintf(errbuf, errcap, "jar: file too large");
        blob.close(blob.ctx);
        return NULL;
    }
    size_t size = (size_t)blob.size;
    if (size == 0) {
        (void)snprintf(errbuf, errcap, "jar: empty file");
        blob.close(blob.ctx);
        return NULL;
    }
    uint8_t *data = (uint8_t *)malloc(size);
    if (data == NULL) {
        (void)snprintf(errbuf, errcap, "jar: out of memory");
        blob.close(blob.ctx);
        return NULL;
    }
    if (blob.read_at(blob.ctx, 0, data, size) != size) {
        (void)snprintf(errbuf, errcap, "jar: cannot read %s", path);
        free(data);
        blob.close(blob.ctx);
        return NULL;
    }
    blob.close(blob.ctx);
    *out_size = size;
    return data;
}

bool sm_jar_open_with_fs(SmJar *jar, SmHalFs *fs, const char *path,
                         char *errbuf, size_t errcap)
{
    if (jar == NULL || path == NULL) {
        return false;
    }
    memset(jar, 0, sizeof(*jar));
    jar->data = read_blob_all(fs, path, &jar->size, errbuf, errcap);
    if (jar->data == NULL) {
        return false;
    }
    if (!sm_zip_open(jar->data, jar->size, &jar->zip, errbuf, errcap)) {
        sm_file_free(jar->data);
        memset(jar, 0, sizeof(*jar));
        return false;
    }
    return true;
}

bool sm_jar_open(SmJar *jar, const char *path, char *errbuf, size_t errcap)
{
    SmHalFs fs;
    sm_stdio_fs_init(&fs);
    if (fs.init != NULL && !fs.init(fs.ctx, errbuf, errcap)) {
        return false;
    }
    bool ok = sm_jar_open_with_fs(jar, &fs, path, errbuf, errcap);
    if (fs.shutdown != NULL) {
        fs.shutdown(fs.ctx);
    }
    return ok;
}

void sm_jar_close(SmJar *jar)
{
    if (jar == NULL) {
        return;
    }
    sm_zip_close(&jar->zip);
    sm_file_free(jar->data);
    memset(jar, 0, sizeof(*jar));
}

bool sm_jar_read_entry(SmJar *jar, const char *name, uint8_t **data,
                       size_t *size, char *errbuf, size_t errcap)
{
    if (jar == NULL || name == NULL) {
        return false;
    }
    const SmZipEntry *entry =
        sm_zip_find(&jar->zip, (const uint8_t *)name,
                    (uint16_t)strlen(name));
    if (entry == NULL) {
        return false;
    }
    return sm_zip_read(&jar->zip, entry, data, size, errbuf, errcap);
}

bool sm_jar_read_resource(void *user, const char *name, uint8_t **data,
                          size_t *size, char *errbuf, size_t errcap)
{
    return sm_jar_read_entry((SmJar *)user, name, data, size, errbuf, errcap);
}

bool sm_jar_read_class(void *user, const uint8_t *name, uint16_t name_length,
                       uint8_t **data, size_t *size, char *errbuf,
                       size_t errcap)
{
    SmJar *jar = (SmJar *)user;
    if (jar == NULL || name == NULL || data == NULL || size == NULL) {
        return false;
    }
    size_t entry_length = (size_t)name_length + 6u;
    char *entry_name = (char *)malloc(entry_length);
    if (entry_name == NULL) {
        return false;
    }
    memcpy(entry_name, name, name_length);
    memcpy(entry_name + name_length, ".class", 6u);
    const SmZipEntry *entry =
        sm_zip_find(&jar->zip, (const uint8_t *)entry_name,
                    (uint16_t)entry_length);
    free(entry_name);
    if (entry == NULL) {
        return false;
    }
    return sm_zip_read(&jar->zip, entry, data, size, errbuf, errcap);
}
