#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hal/shared/fs_stdio.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/statvfs.h>
#define _mkdir(path) mkdir(path, 0777)
#endif

/* PC implementation of the read-only blob seam.  A blob owns one FILE*, so
 * concurrent opens are independent; each blob is used by one thread at a
 * time (jar loading is sequential). */

typedef struct PcBlob {
    FILE *file;
} PcBlob;

#ifdef _WIN32
static FILE *pc_fopen_utf8(const char *path, const char *mode)
{
    if (path == NULL || mode == NULL) {
        return NULL;
    }
    wchar_t wide_path[32768];
    wchar_t wide_mode[16];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) <=
            0 ||
        MultiByteToWideChar(CP_UTF8, 0, mode, -1, wide_mode,
                            (int)(sizeof(wide_mode) / sizeof(wide_mode[0]))) <=
            0) {
        return NULL;
    }
    FILE *file = _wfopen(wide_path, wide_mode);
    if (file == NULL &&
        MultiByteToWideChar(CP_ACP, 0, path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) >
            0) {
        file = _wfopen(wide_path, wide_mode);
    }
    return file;
}
#else
static FILE *pc_fopen_utf8(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif

/* Windows/headless compatibility layer: MIDP sees the historical C:/ and
 * E:/ roots, while both are ordinary directories under one sandbox.  This is
 * policy of this backend, not a core assumption. */
static const char *const pc_roots[] = {"C:/", "E:/"};

static bool pc_init(void *ctx, char *errbuf, size_t errcap)
{
    SmHalFs *fs = (SmHalFs *)ctx;
    if (fs != NULL && fs->root[0] != '\0' && fs->mkdirs != NULL) {
        return fs->mkdirs(NULL, fs->root, errbuf, errcap);
    }
    (void)errbuf;
    (void)errcap;
    return true;
}

static void pc_shutdown(void *ctx)
{
    (void)ctx;
}

static size_t pc_read_at(void *ctx, uint64_t offset, void *dst, size_t len)
{
    PcBlob *blob = (PcBlob *)ctx;
    if (blob == NULL || blob->file == NULL || dst == NULL || len == 0) {
        return 0;
    }
    /* fseek takes long.  PC host jars are well below 2 GB; reject larger
     * offsets instead of truncating them. */
    if (offset > (uint64_t)LONG_MAX) {
        return 0;
    }
    if (fseek(blob->file, (long)offset, SEEK_SET) != 0) {
        return 0;
    }
    return fread(dst, 1, len, blob->file);
}

static void pc_close(void *ctx)
{
    PcBlob *blob = (PcBlob *)ctx;
    if (blob == NULL) {
        return;
    }
    if (blob->file != NULL) {
        (void)fclose(blob->file);
    }
    free(blob);
}

static bool pc_open_read(void *ctx, const char *name, SmHalBlob *out,
                         char *errbuf, size_t errcap)
{
    (void)ctx;
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (name == NULL || name[0] == '\0') {
        (void)snprintf(errbuf, errcap, "fs: missing path");
        return false;
    }
    FILE *file = pc_fopen_utf8(name, "rb");
    if (file == NULL) {
        (void)snprintf(errbuf, errcap, "fs: cannot open %s", name);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot seek %s", name);
        (void)fclose(file);
        return false;
    }
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot size %s", name);
        (void)fclose(file);
        return false;
    }
    PcBlob *blob = (PcBlob *)calloc(1, sizeof(*blob));
    if (blob == NULL) {
        (void)snprintf(errbuf, errcap, "fs: out of memory");
        (void)fclose(file);
        return false;
    }
    blob->file = file;
    out->ctx = blob;
    out->size = (uint64_t)size;
    out->read_at = pc_read_at;
    out->close = pc_close;
    return true;
}

/* ---- JSR-75 path surface ------------------------------------------------ */

typedef struct PcFile {
    FILE *file;
} PcFile;

#if !defined(_WIN32)
/* POSIX has no portable user-visible hidden attribute.  Emulate it with a
 * dot-prefixed sidecar in the same directory (".<name>.j2me-hidden"), so
 * the file itself keeps its path and content.  The sidecar is filtered from
 * directory listings. */
static bool pc_hidden_marker_path(const char *path, char *out, size_t cap)
{
    if (path == NULL || out == NULL || cap == 0) {
        return false;
    }
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/') {
        end--;
    }
    size_t start = end;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }
    if (start == end) {
        return false;
    }
    int written = snprintf(out, cap, "%.*s.%.*s.j2me-hidden",
                           (int)start, path, (int)(end - start), path + start);
    return written > 0 && (size_t)written < cap;
}

static bool pc_hidden_marker_name(const char *name)
{
    static const char suffix[] = ".j2me-hidden";
    if (name == NULL) {
        return false;
    }
    size_t length = strlen(name);
    size_t suffix_length = sizeof(suffix) - 1;
    return length > suffix_length &&
           strcmp(name + length - suffix_length, suffix) == 0;
}

static bool pc_hidden_marker_exists(const char *path)
{
    char marker[1200];
    if (!pc_hidden_marker_path(path, marker, sizeof(marker))) {
        return false;
    }
    struct stat info;
    return stat(marker, &info) == 0;
}

static bool pc_hidden_marker_set(const char *path, bool hidden,
                                 char *errbuf, size_t errcap)
{
    char marker[1200];
    if (!pc_hidden_marker_path(path, marker, sizeof(marker))) {
        (void)snprintf(errbuf, errcap, "fs: invalid hidden path %s", path);
        return false;
    }
    if (hidden) {
        FILE *file = fopen(marker, "wb");
        if (file == NULL) {
            (void)snprintf(errbuf, errcap, "fs: cannot set hidden %s", path);
            return false;
        }
        (void)fclose(file);
        return true;
    }
    if (remove(marker) != 0 && errno != ENOENT) {
        (void)snprintf(errbuf, errcap, "fs: cannot clear hidden %s", path);
        return false;
    }
    return true;
}
#endif

static bool pc_fs_is_hidden(const char *path)
{
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
#else
    const char *name = strrchr(path, '/');
    name = name != NULL ? name + 1 : path;
    if (name[0] == '.' && name[1] != '\0' && strcmp(name, "..") != 0) {
        return true;
    }
    return pc_hidden_marker_exists(path);
#endif
}

static int64_t pc_fs_modified_ms(const char *path, const struct stat *info)
{
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &data)) {
        ULARGE_INTEGER ticks;
        ticks.LowPart = data.ftLastWriteTime.dwLowDateTime;
        ticks.HighPart = data.ftLastWriteTime.dwHighDateTime;
        /* FILETIME is 100 ns since 1601-01-01; Unix epoch is 11644473600 s. */
        const int64_t epoch_ticks = 116444736000000000LL;
        return ((int64_t)ticks.QuadPart - epoch_ticks) / 10000;
    }
#elif defined(__linux__) && defined(_POSIX_C_SOURCE) && \
    _POSIX_C_SOURCE >= 200809L
    return (int64_t)info->st_mtim.tv_sec * 1000 +
           (int64_t)(info->st_mtim.tv_nsec / 1000000);
#elif defined(__APPLE__)
    return (int64_t)info->st_mtimespec.tv_sec * 1000 +
           (int64_t)(info->st_mtimespec.tv_nsec / 1000000);
#endif
    return (int64_t)info->st_mtime * 1000;
}

static bool pc_fs_stat(void *ctx, const char *path, SmFsInfo *out,
                       char *errbuf, size_t errcap)
{
    (void)ctx;
    if (out == NULL || path == NULL) {
        (void)snprintf(errbuf, errcap, "fs: invalid stat");
        return false;
    }
    memset(out, 0, sizeof(*out));
    struct stat info;
    if (stat(path, &info) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) {
            return true;
        }
        (void)snprintf(errbuf, errcap, "fs: cannot stat %s", path);
        return false;
    }
    out->exists = true;
    out->is_dir = S_ISDIR(info.st_mode);
    out->is_hidden = pc_fs_is_hidden(path);
#ifdef _WIN32
    out->can_read = _access(path, 4) == 0;
    out->can_write = _access(path, 2) == 0;
#else
    out->can_read = access(path, R_OK) == 0;
    out->can_write = access(path, W_OK) == 0;
#endif
    out->size = (uint64_t)info.st_size;
    out->modified_ms = pc_fs_modified_ms(path, &info);
    return true;
}

static bool pc_fs_available(void *ctx, const char *path, uint64_t *bytes,
                            char *errbuf, size_t errcap)
{
    (void)ctx;
    if (path == NULL || bytes == NULL) {
        (void)snprintf(errbuf, errcap, "fs: invalid available size");
        return false;
    }
#ifdef _WIN32
    char full[1024];
    if (_fullpath(full, path, sizeof(full)) == NULL) {
        (void)snprintf(errbuf, errcap, "fs: cannot resolve %s", path);
        return false;
    }
    char root[4] = {full[0], ':', '\\', '\0'};
    char unc[1024];
    const char *volume = root;
    if (full[0] == '\\' && full[1] == '\\') {
        /* \\server\share\... -> keep the server/share prefix. */
        size_t n = 2;
        while (full[n] != '\0' && full[n] != '\\') {
            n++;
        }
        if (full[n] == '\\') {
            n++;
        }
        while (full[n] != '\0' && full[n] != '\\') {
            n++;
        }
        if (full[n] == '\\') {
            n++;
        }
        if (n >= sizeof(unc) || full[2] == '\0') {
            (void)snprintf(errbuf, errcap, "fs: cannot resolve volume %s",
                           path);
            return false;
        }
        memcpy(unc, full, n);
        unc[n] = '\0';
        volume = unc;
    }
    ULARGE_INTEGER free_bytes;
    if (!GetDiskFreeSpaceExA(volume, &free_bytes, NULL, NULL)) {
        (void)snprintf(errbuf, errcap, "fs: cannot query free space %s",
                       volume);
        return false;
    }
    *bytes = (uint64_t)free_bytes.QuadPart;
    return true;
#else
    struct statvfs info;
    if (statvfs(path, &info) != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot query free space %s",
                       path);
        return false;
    }
    *bytes = (uint64_t)info.f_bavail * (uint64_t)info.f_frsize;
    return true;
#endif
}

static bool pc_fs_set_hidden(void *ctx, const char *path, bool hidden,
                             char *errbuf, size_t errcap)
{
    (void)ctx;
    if (path == NULL) {
        (void)snprintf(errbuf, errcap, "fs: invalid hidden path");
        return false;
    }
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        (void)snprintf(errbuf, errcap, "fs: cannot stat %s", path);
        return false;
    }
    if (hidden) {
        attributes |= FILE_ATTRIBUTE_HIDDEN;
    } else {
        attributes &= ~(DWORD)FILE_ATTRIBUTE_HIDDEN;
    }
    if (!SetFileAttributesA(path, attributes)) {
        (void)snprintf(errbuf, errcap, "fs: cannot set hidden %s", path);
        return false;
    }
    return true;
#else
    return pc_hidden_marker_set(path, hidden, errbuf, errcap);
#endif
}

static int64_t pc_file_tell(void *ctx)
{
    PcFile *file = (PcFile *)ctx;
    return file != NULL && file->file != NULL ? (int64_t)ftell(file->file)
                                              : -1;
}

static int64_t pc_file_size(void *ctx)
{
    PcFile *file = (PcFile *)ctx;
    if (file == NULL || file->file == NULL) {
        return -1;
    }
    long position = ftell(file->file);
    if (position < 0 || fseek(file->file, 0, SEEK_END) != 0) {
        return -1;
    }
    long size = ftell(file->file);
    (void)fseek(file->file, position, SEEK_SET);
    return size >= 0 ? (int64_t)size : -1;
}

static bool pc_file_seek(void *ctx, int64_t offset)
{
    PcFile *file = (PcFile *)ctx;
    return file != NULL && file->file != NULL && offset >= 0 &&
           offset <= (int64_t)LONG_MAX &&
           fseek(file->file, (long)offset, SEEK_SET) == 0;
}

static int32_t pc_file_read(void *ctx, void *dst, int32_t length)
{
    PcFile *file = (PcFile *)ctx;
    if (file == NULL || file->file == NULL || length < 0) {
        return -1;
    }
    size_t got = fread(dst, 1, (size_t)length, file->file);
    if (got == 0 && ferror(file->file)) {
        return -1;
    }
    return (int32_t)got;
}

static int32_t pc_file_write(void *ctx, const void *src, int32_t length)
{
    PcFile *file = (PcFile *)ctx;
    if (file == NULL || file->file == NULL || length < 0) {
        return -1;
    }
    size_t put = fwrite(src, 1, (size_t)length, file->file);
    return put == (size_t)length ? length : -1;
}

static bool pc_file_flush(void *ctx)
{
    PcFile *file = (PcFile *)ctx;
    return file != NULL && file->file != NULL && fflush(file->file) == 0;
}

static void pc_file_close(void *ctx)
{
    PcFile *file = (PcFile *)ctx;
    if (file == NULL) {
        return;
    }
    if (file->file != NULL) {
        (void)fclose(file->file);
    }
    free(file);
}

static bool pc_fs_open(void *ctx, const char *path, const char *mode,
                       int64_t offset, SmHalFile *out, char *errbuf,
                       size_t errcap)
{
    (void)ctx;
    if (out == NULL || path == NULL || mode == NULL) {
        (void)snprintf(errbuf, errcap, "fs: invalid open");
        return false;
    }
    memset(out, 0, sizeof(*out));
    const char *open_mode = "rb";
    if (strcmp(mode, "w") == 0) {
        open_mode = "wb";
    } else if (strcmp(mode, "rw") == 0) {
        FILE *probe = pc_fopen_utf8(path, "rb");
        if (probe != NULL) {
            (void)fclose(probe);
            open_mode = "r+b";
        } else {
            open_mode = "w+b";
        }
    }
    FILE *file = pc_fopen_utf8(path, open_mode);
    if (file == NULL) {
        (void)snprintf(errbuf, errcap, "fs: cannot open %s", path);
        return false;
    }
    if (offset > 0) {
        if (offset > (int64_t)LONG_MAX ||
            fseek(file, (long)offset, SEEK_SET) != 0) {
            (void)fclose(file);
            (void)snprintf(errbuf, errcap, "fs: cannot seek %s", path);
            return false;
        }
        if (fseek(file, 0, SEEK_END) == 0 && ftell(file) < (long)offset) {
            if (fseek(file, (long)offset - 1, SEEK_SET) == 0) {
                (void)fputc(0, file);
            }
            (void)fseek(file, (long)offset, SEEK_SET);
        }
    }
    PcFile *wrapper = (PcFile *)calloc(1, sizeof(*wrapper));
    if (wrapper == NULL) {
        (void)fclose(file);
        (void)snprintf(errbuf, errcap, "fs: out of memory");
        return false;
    }
    wrapper->file = file;
    out->ctx = wrapper;
    out->tell = pc_file_tell;
    out->size = pc_file_size;
    out->seek = pc_file_seek;
    out->read = pc_file_read;
    out->write = pc_file_write;
    out->flush = pc_file_flush;
    out->close = pc_file_close;
    return true;
}

static bool pc_fs_mkdirs(void *ctx, const char *path, char *errbuf,
                         size_t errcap)
{
    (void)ctx;
    if (path == NULL || path[0] == '\0') {
        (void)snprintf(errbuf, errcap, "fs: invalid mkdir");
        return false;
    }
    char buffer[1024];
    if (strlen(path) >= sizeof(buffer)) {
        (void)snprintf(errbuf, errcap, "fs: path too long");
        return false;
    }
    (void)snprintf(buffer, sizeof(buffer), "%s", path);
    for (char *p = buffer + 1; *p != '\0'; p++) {
        if (*p != '/' && *p != '\\') {
            continue;
        }
        char saved = *p;
        *p = '\0';
        if (buffer[0] != '\0' && buffer[strlen(buffer) - 1] != ':') {
            if (_mkdir(buffer) != 0 && errno != EEXIST) {
                (void)snprintf(errbuf, errcap, "fs: cannot mkdir %s",
                               buffer);
                return false;
            }
        }
        *p = saved;
    }
    if (_mkdir(buffer) != 0 && errno != EEXIST) {
        (void)snprintf(errbuf, errcap, "fs: cannot mkdir %s", path);
        return false;
    }
    return true;
}

static bool pc_fs_remove(void *ctx, const char *path, char *errbuf,
                         size_t errcap)
{
    SmFsInfo info;
    if (!pc_fs_stat(ctx, path, &info, errbuf, errcap)) {
        return false;
    }
    if (!info.exists) {
        (void)snprintf(errbuf, errcap, "fs: no such path %s", path);
        return false;
    }
#ifdef _WIN32
    int result = info.is_dir ? _rmdir(path) : remove(path);
#else
    int result = remove(path);
#endif
    if (result != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot remove %s", path);
        return false;
    }
#ifndef _WIN32
    char marker[1200];
    if (pc_hidden_marker_path(path, marker, sizeof(marker))) {
        (void)remove(marker);
    }
#endif
    return true;
}

static bool pc_fs_rename(void *ctx, const char *from, const char *to,
                         char *errbuf, size_t errcap)
{
    SmFsInfo target;
    if (!pc_fs_stat(ctx, to, &target, errbuf, errcap)) {
        return false;
    }
    if (target.exists) {
        (void)snprintf(errbuf, errcap, "fs: target exists %s", to);
        return false;
    }
    if (rename(from, to) != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot rename %s", from);
        return false;
    }
#ifndef _WIN32
    char from_marker[1200];
    char to_marker[1200];
    if (pc_hidden_marker_path(from, from_marker, sizeof(from_marker)) &&
        pc_hidden_marker_path(to, to_marker, sizeof(to_marker))) {
        /* Best effort: a missing source marker (not hidden) is expected. */
        (void)rename(from_marker, to_marker);
    }
#endif
    return true;
}

static bool pc_fs_truncate(void *ctx, const char *path, int64_t size,
                           char *errbuf, size_t errcap)
{
    (void)ctx;
    if (size < 0) {
        (void)snprintf(errbuf, errcap, "fs: negative truncate");
        return false;
    }
    FILE *file = fopen(path, "r+b");
    if (file == NULL) {
        (void)snprintf(errbuf, errcap, "fs: cannot truncate %s", path);
        return false;
    }
#ifdef _WIN32
    int result = _chsize_s(_fileno(file), size);
#else
    int result = ftruncate(fileno(file), (off_t)size);
#endif
    (void)fclose(file);
    if (result != 0) {
        (void)snprintf(errbuf, errcap, "fs: cannot truncate %s", path);
        return false;
    }
    return true;
}

static bool pc_fs_list(void *ctx, const char *path, SmFsListFn fn, void *user,
                       char *errbuf, size_t errcap)
{
    (void)ctx;
    DIR *dir = opendir(path);
    if (dir == NULL) {
        (void)snprintf(errbuf, errcap, "fs: cannot list %s", path);
        return false;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
#ifndef _WIN32
        if (pc_hidden_marker_name(entry->d_name)) {
            continue;
        }
#endif
        char full[1024];
        if (snprintf(full, sizeof(full), "%s/%s", path, entry->d_name) >=
            (int)sizeof(full)) {
            continue;
        }
        struct stat info;
        bool is_dir = stat(full, &info) == 0 && S_ISDIR(info.st_mode);
        fn(user, entry->d_name, is_dir, pc_fs_is_hidden(full));
    }
    (void)closedir(dir);
    return true;
}

static void pc_fs_set_root(SmHalFs *fs)
{
    const char *root = getenv("SHARME_FILES_ROOT");
    if (root != NULL && root[0] != '\0') {
        (void)snprintf(fs->root, sizeof(fs->root), "%s", root);
        return;
    }
#ifdef _WIN32
    const char *appdata = getenv("APPDATA");
    if (appdata != NULL && appdata[0] != '\0') {
        (void)snprintf(fs->root, sizeof(fs->root), "%s\\J2ME\\files",
                       appdata);
        return;
    }
#endif
    (void)snprintf(fs->root, sizeof(fs->root), "j2me-files");
}

static bool pc_fs_resolve(void *ctx, const char *root, const char *relative,
                          char *path, size_t path_cap, char *errbuf,
                          size_t errcap)
{
    SmHalFs *fs = (SmHalFs *)ctx;
    if (fs == NULL || fs->root[0] == '\0' || root == NULL || path == NULL ||
        path_cap == 0) {
        (void)snprintf(errbuf, errcap, "fs: invalid resolve");
        return false;
    }
    if (strlen(root) < 2 || root[1] != ':' || root[2] == '\0' ||
        (root[2] != '/' && root[2] != '\\')) {
        (void)snprintf(errbuf, errcap, "fs: unknown root %s", root);
        return false;
    }
    char drive = root[0];
    if (drive >= 'A' && drive <= 'Z') {
        drive = (char)(drive - 'A' + 'a');
    }
    if (drive != 'c' && drive != 'e') {
        (void)snprintf(errbuf, errcap, "fs: unknown root %s", root);
        return false;
    }
    size_t used = 0;
    size_t root_length = strlen(fs->root);
    if (root_length + 4u >= path_cap) {
        (void)snprintf(errbuf, errcap, "fs: path too long");
        return false;
    }
    memcpy(path, fs->root, root_length);
    used = root_length;
    if (path[used - 1] != '/' && path[used - 1] != '\\') {
        path[used++] = '/';
    }
    path[used++] = drive;
    size_t relative_length = relative != NULL ? strlen(relative) : 0;
    if (relative_length > 0) {
        if (used + 1u + relative_length >= path_cap) {
            (void)snprintf(errbuf, errcap, "fs: path too long");
            return false;
        }
        path[used++] = '/';
        memcpy(path + used, relative, relative_length);
        used += relative_length;
    }
    path[used] = '\0';
    return true;
}

void sm_stdio_fs_init_at(SmHalFs *fs, const char *root)
{
    if (fs == NULL) {
        return;
    }
    memset(fs, 0, sizeof(*fs));
    fs->ctx = fs;
    fs->init = pc_init;
    fs->open_read = pc_open_read;
    fs->shutdown = pc_shutdown;
    fs->roots = pc_roots;
    fs->root_count = sizeof(pc_roots) / sizeof(pc_roots[0]);
    fs->resolve = pc_fs_resolve;
    if (root != NULL && root[0] != '\0') {
        (void)snprintf(fs->root, sizeof(fs->root), "%s", root);
    } else {
        pc_fs_set_root(fs);
    }
    fs->stat = pc_fs_stat;
    fs->available = pc_fs_available;
    fs->set_hidden = pc_fs_set_hidden;
    fs->open = pc_fs_open;
    fs->mkdirs = pc_fs_mkdirs;
    fs->remove = pc_fs_remove;
    fs->rename = pc_fs_rename;
    fs->truncate = pc_fs_truncate;
    fs->list = pc_fs_list;
}

void sm_stdio_fs_init(SmHalFs *fs)
{
    sm_stdio_fs_init_at(fs, NULL);
}
