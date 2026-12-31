#ifndef J2ME_HAL_FS_H
#define J2ME_HAL_FS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Storage seam.
 *
 * Two different needs are deliberately kept apart:
 *
 *   1. Read-only random access to an installed JAR (SmHalBlob).  The archive
 *      may live on a PC path, an Android SAF/content URI, or a FATFS/SD file.
 *      The core only sees bytes; it never sees a path, FILE* or Java object.
 *   2. MIDP RecordStore persistence (hal/rms.h).  RMS keeps its named
 *      load/save/delete/list seam; do not force it through the blob API.
 *
 * JSR-75 path/directory operations live in the optional file hooks below.
 * The backend also owns the guest-visible root table and the URL-to-host
 * mapping (SmHalFs.roots / resolve); the core has no C:/ or E:/ knowledge.
 * The read-only blob API stays stable and independent of them.
 */

typedef struct SmHalBlob {
    void *ctx;
    /* Filled by SmHalFs.open_read(). */
    uint64_t size;
    /* Reads up to len bytes at absolute offset.  Returns bytes read; a short
     * read means EOF or an I/O error.  The caller owns dst. */
    size_t (*read_at)(void *ctx, uint64_t offset, void *dst, size_t len);
    void (*close)(void *ctx);
} SmHalBlob;

/* JSR-75 path service.  Paths are backend-defined host paths produced by
 * SmHalFs.resolve(); the runtime only parses the guest URL and validates the
 * root-relative path before calling these hooks. */
typedef struct SmFsInfo {
    bool exists;
    bool is_dir;
    bool is_hidden;
    /* Access bits used by FileConnection.canRead()/canWrite().  A backend
     * that cannot query permissions may leave both false; the core then
     * reports "not readable/writable" rather than inventing a permission. */
    bool can_read;
    bool can_write;
    uint64_t size;
    int64_t modified_ms;
} SmFsInfo;

typedef struct SmHalFile {
    void *ctx;
    int64_t (*tell)(void *ctx);
    int64_t (*size)(void *ctx);
    bool (*seek)(void *ctx, int64_t offset);
    int32_t (*read)(void *ctx, void *dst, int32_t length);
    int32_t (*write)(void *ctx, const void *src, int32_t length);
    bool (*flush)(void *ctx);
    void (*close)(void *ctx);
} SmHalFile;

typedef void (*SmFsListFn)(void *user, const char *name, bool is_dir,
                           bool is_hidden);

typedef struct SmHalFs {
    void *ctx;
    /* Mounts the platform store and creates app-private directories.  Called
     * once before any open.  Returns false with an ASCII diagnostic. */
    bool (*init)(void *ctx, char *errbuf, size_t errcap);
    /* Opens a read-only blob.  `name` is platform-defined: a filesystem path
     * on PC/ESP32, or an opaque handle/URI supplied by the Android glue.  On
     * failure returns false, writes an ASCII diagnostic, and leaves *out
     * zeroed. */
    bool (*open_read)(void *ctx, const char *name, SmHalBlob *out,
                      char *errbuf, size_t errcap);
    void (*shutdown)(void *ctx);
    /* Guest-visible JSR-75 roots.  The backend owns the strings and keeps
     * them alive for the lifetime of the SmHalFs.  Names normally end with
     * '/', for example "C:/", "E:/", "SDCard/" or "/".  The core never
     * invents or rewrites these names; it only matches a file URL against
     * this table and passes the matched root to resolve(). */
    const char *const *roots;
    size_t root_count;
    /* Maps a guest root (one entry from roots) plus a normalized,
     * root-relative path to a host path.  `relative` has no leading slash,
     * no "."/".." segments and uses '/' separators.  This is where each
     * platform owns its sandbox policy (PC: C:/E: -> <root>/c,e; ESP32:
     * SDCard/ -> /sdcard/..., etc.). */
    bool (*resolve)(void *ctx, const char *root, const char *relative,
                    char *path, size_t path_cap, char *errbuf, size_t errcap);
    /* Backend-private storage root for backends that use one directory.
     * The core never reads or writes this field. */
    char root[1024];
    /* Path operations.  Optional; JSR-75 reports ConnectionNotFound when the
     * backend does not provide them. */
    bool (*stat)(void *ctx, const char *path, SmFsInfo *out,
                 char *errbuf, size_t errcap);
    /* Free bytes available on the volume containing `path`.  Optional; the
     * core keeps the oracle's 64 MiB fallback when no hook is installed. */
    bool (*available)(void *ctx, const char *path, uint64_t *bytes,
                      char *errbuf, size_t errcap);
    /* Sets/clears the platform hidden attribute.  Optional; a backend that
     * cannot represent hidden files may leave this NULL. */
    bool (*set_hidden)(void *ctx, const char *path, bool hidden,
                       char *errbuf, size_t errcap);
    bool (*open)(void *ctx, const char *path, const char *mode,
                 int64_t offset, SmHalFile *out, char *errbuf, size_t errcap);
    bool (*mkdirs)(void *ctx, const char *path, char *errbuf, size_t errcap);
    bool (*remove)(void *ctx, const char *path, char *errbuf, size_t errcap);
    bool (*rename)(void *ctx, const char *from, const char *to,
                   char *errbuf, size_t errcap);
    bool (*truncate)(void *ctx, const char *path, int64_t size,
                     char *errbuf, size_t errcap);
    bool (*list)(void *ctx, const char *path, SmFsListFn fn, void *user,
                 char *errbuf, size_t errcap);
} SmHalFs;

#endif
