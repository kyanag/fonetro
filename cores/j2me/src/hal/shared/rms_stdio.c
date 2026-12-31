#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host/file.h"
#include "hal/shared/rms_stdio.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define SM_MKDIR_ONE(path) _mkdir(path)
#else
#include <dirent.h>
#include <sys/stat.h>
#define SM_MKDIR_ONE(path) mkdir(path, 0777)
#endif

#define SM_RMS_PATH_MAX 1024

struct SmStdioRms {
    char root[SM_RMS_PATH_MAX];
};

static bool rms_trace_enabled(void)
{
    const char *trace = getenv("SHARME_TRACE");
    return trace != NULL && strstr(trace, "rms") != NULL;
}

static bool ensure_dir(const char *path)
{
    if (SM_MKDIR_ONE(path) == 0) {
        return true;
    }
    return errno == EEXIST;
}

/* Per-game roots are nested (%APPDATA%\J2ME\rms\<hash>), so create every
 * component instead of only the leaf. */
static void ensure_dir_tree(const char *path)
{
    char temp[SM_RMS_PATH_MAX];
    size_t length = strlen(path);
    if (length == 0 || length >= sizeof(temp)) {
        return;
    }
    memcpy(temp, path, length + 1u);
    for (char *cursor = temp + 1; *cursor != '\0'; cursor++) {
        if (*cursor == '\\' || *cursor == '/') {
            char separator = *cursor;
            *cursor = '\0';
            (void)ensure_dir(temp);
            *cursor = separator;
        }
    }
    (void)ensure_dir(temp);
}

SmStdioRms *sm_stdio_rms_create_at(const char *root)
{
    if (root == NULL || root[0] == '\0') {
        return NULL;
    }
    size_t length = strlen(root);
    if (length >= sizeof(((SmStdioRms *)0)->root)) {
        return NULL;
    }
    SmStdioRms *rms = (SmStdioRms *)calloc(1, sizeof(*rms));
    if (rms == NULL) {
        return NULL;
    }
    memcpy(rms->root, root, length + 1u);
    ensure_dir_tree(rms->root);
    return rms;
}

SmStdioRms *sm_stdio_rms_create(void)
{
    return sm_stdio_rms_create_at(getenv("SHARME_RMS_ROOT"));
}

void sm_stdio_rms_destroy(SmStdioRms *rms)
{
    free(rms);
}

static bool rms_path(const SmStdioRms *rms, const char *name, bool temporary,
                     char *out, size_t cap)
{
    if (rms == NULL || name == NULL || out == NULL || cap == 0) {
        return false;
    }
    char encoded[SM_RMS_NAME_CAP];
    if (!sm_rms_encode_name(name, encoded, sizeof(encoded))) {
        return false;
    }
    size_t root_length = strlen(rms->root);
    bool has_separator = root_length > 0 &&
                         (rms->root[root_length - 1] == '/' ||
                          rms->root[root_length - 1] == '\\');
    int written = snprintf(out, cap, has_separator ? "%s" : "%s/", rms->root);
    if (written < 0 || (size_t)written >= cap) {
        return false;
    }
    size_t pos = (size_t)written;
    size_t name_length = strlen(encoded);
    if (name_length > cap - pos) {
        return false;
    }
    memcpy(out + pos, encoded, name_length);
    pos += name_length;
    const char suffix[] = ".rms";
    const char temp_suffix[] = ".rms.tmp";
    const char *tail = temporary ? temp_suffix : suffix;
    size_t tail_length = strlen(tail);
    if (tail_length + 1u > cap - pos) {
        return false;
    }
    memcpy(out + pos, tail, tail_length + 1u);
    return true;
}

bool sm_stdio_rms_load(void *user, const char *name, uint8_t **data,
                      size_t *size)
{
    if (data == NULL || size == NULL) {
        return false;
    }
    *data = NULL;
    *size = 0;
    char path[SM_RMS_PATH_MAX];
    if (!rms_path((const SmStdioRms *)user, name, false, path, sizeof(path))) {
        return false;
    }
    char err[128];
    uint8_t *bytes = sm_file_read(path, size, err, sizeof(err));
    if (bytes == NULL) {
        if (rms_trace_enabled()) {
            fprintf(stderr, "rms load name=%s miss\n", name);
            fflush(stderr);
        }
        return false;
    }
    if (rms_trace_enabled()) {
        fprintf(stderr, "rms load name=%s size=%lu\n", name,
                (unsigned long)*size);
        fflush(stderr);
    }
    *data = bytes;
    return true;
}

bool sm_stdio_rms_save(void *user, const char *name, const uint8_t *data,
                      size_t size)
{
    char path[SM_RMS_PATH_MAX];
    char temp_path[SM_RMS_PATH_MAX];
    if (!rms_path((const SmStdioRms *)user, name, false, path, sizeof(path)) ||
        !rms_path((const SmStdioRms *)user, name, true, temp_path,
                  sizeof(temp_path))) {
        return false;
    }
    if (!ensure_dir(((const SmStdioRms *)user)->root)) {
        return false;
    }
    char err[128];
    bool ok = sm_file_write_atomic(path, temp_path, data, size, err,
                                   sizeof(err));
    if (rms_trace_enabled()) {
        fprintf(stderr, "rms save name=%s size=%lu %s\n", name,
                (unsigned long)size, ok ? "ok" : "fail");
        fflush(stderr);
    }
    return ok;
}

static bool is_store_file(const char *name)
{
    static const char suffix[] = ".rms";
    size_t length = strlen(name);
    size_t suffix_length = sizeof(suffix) - 1u;
    return length > suffix_length &&
           memcmp(name + length - suffix_length, suffix, suffix_length) == 0;
}

static bool rms_root_prefix(const SmStdioRms *rms, char *out, size_t cap)
{
    if (rms == NULL || out == NULL || cap == 0 || rms->root[0] == '\0') {
        return false;
    }
    size_t length = strlen(rms->root);
    bool has_separator = rms->root[length - 1u] == '/' ||
                         rms->root[length - 1u] == '\\';
    int written = snprintf(out, cap, has_separator ? "%s" : "%s/", rms->root);
    return written >= 0 && (size_t)written < cap;
}

SmRmsDeleteResult sm_stdio_rms_delete(void *user, const char *name)
{
    char path[SM_RMS_PATH_MAX];
    char temp_path[SM_RMS_PATH_MAX];
    if (!rms_path((const SmStdioRms *)user, name, false, path, sizeof(path))) {
        return SM_RMS_DELETE_ERROR;
    }
    bool deleted = remove(path) == 0;
    int remove_error = deleted ? 0 : errno;
    if (rms_path((const SmStdioRms *)user, name, true, temp_path,
                 sizeof(temp_path))) {
        (void)remove(temp_path);
    }
    if (rms_trace_enabled()) {
        fprintf(stderr, "rms delete name=%s %s\n", name,
                deleted ? "ok" : (remove_error == ENOENT ? "missing"
                                                         : "fail"));
        fflush(stderr);
    }
    if (deleted) {
        return SM_RMS_DELETE_OK;
    }
    return remove_error == ENOENT ? SM_RMS_DELETE_NOT_FOUND
                                  : SM_RMS_DELETE_ERROR;
}

bool sm_stdio_rms_list(void *user, bool (*visit)(void *ctx, const char *name),
                      void *ctx)
{
    const SmStdioRms *rms = (const SmStdioRms *)user;
    char prefix[SM_RMS_PATH_MAX];
    if (visit == NULL || !rms_root_prefix(rms, prefix, sizeof(prefix))) {
        return false;
    }
    char pattern[SM_RMS_PATH_MAX];
    int written = snprintf(pattern, sizeof(pattern), "%s*.rms", prefix);
    if (written < 0 || (size_t)written >= sizeof(pattern)) {
        return false;
    }
#ifdef _WIN32
    WIN32_FIND_DATAA entry;
    HANDLE find = FindFirstFileA(pattern, &entry);
    if (find == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    bool ok = true;
    do {
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        const char *file = entry.cFileName;
        if (!is_store_file(file)) {
            continue;
        }
        size_t length = strlen(file) - 4u;
        char stem[SM_RMS_PATH_MAX];
        if (length >= sizeof(stem)) {
            ok = false;
            break;
        }
        memcpy(stem, file, length);
        stem[length] = '\0';
        char name[SM_RMS_NAME_CAP];
        if (!sm_rms_decode_name(stem, name, sizeof(name))) {
            continue;
        }
        if (!visit(ctx, name)) {
            ok = false;
            break;
        }
    } while (FindNextFileA(find, &entry) != 0);
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) {
        ok = false;
    }
    (void)FindClose(find);
    return ok;
#else
    DIR *dir = opendir(rms->root);
    if (dir == NULL) {
        return errno == ENOENT;
    }
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!is_store_file(entry->d_name)) {
            continue;
        }
        size_t length = strlen(entry->d_name) - 4u;
        char stem[SM_RMS_PATH_MAX];
        if (length >= sizeof(stem)) {
            ok = false;
            break;
        }
        memcpy(stem, entry->d_name, length);
        stem[length] = '\0';
        char name[SM_RMS_NAME_CAP];
        if (!sm_rms_decode_name(stem, name, sizeof(name))) {
            continue;
        }
        if (!visit(ctx, name)) {
            ok = false;
            break;
        }
    }
    (void)closedir(dir);
    return ok;
#endif
}
