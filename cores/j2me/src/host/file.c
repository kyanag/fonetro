#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host/file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static void sm_file_error(char *errbuf, size_t errcap, const char *path)
{
    if (errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "cannot read %s", path);
    }
}

#ifdef _WIN32
/* Paths in the launcher/library are UTF-8 on every host.  The Windows CRT
 * fopen() still interprets bytes in the active code page, so convert at the
 * fopen boundary; this is what lets a Unicode game folder show up. */
static bool sm_file_wide_path(const char *path, wchar_t *out, size_t cap)
{
    if (path == NULL || out == NULL || cap == 0) {
        return false;
    }
    int count = MultiByteToWideChar(CP_UTF8, 0, path, -1, out, (int)cap);
    return count > 0;
}

static FILE *sm_file_open(const char *path, const char *mode)
{
    wchar_t wide[32768];
    wchar_t wide_mode[8];
    if (!sm_file_wide_path(path, wide, sizeof(wide) / sizeof(wide[0])) ||
        !sm_file_wide_path(mode, wide_mode,
                           sizeof(wide_mode) / sizeof(wide_mode[0]))) {
        return NULL;
    }
    FILE *file = _wfopen(wide, wide_mode);
    if (file == NULL && path != NULL) {
        /* CLI argv still arrives in the process ANSI code page. */
        int count = MultiByteToWideChar(CP_ACP, 0, path, -1, wide,
                                        (int)(sizeof(wide) / sizeof(wide[0])));
        if (count > 0) {
            file = _wfopen(wide, wide_mode);
        }
    }
    return file;
}
#else
static FILE *sm_file_open(const char *path, const char *mode)
{
    return fopen(path, mode);
}
#endif

uint8_t *sm_file_read(const char *path, size_t *out_size,
                      char *errbuf, size_t errcap)
{
    if (out_size != NULL) {
        *out_size = 0;
    }
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    if (path == NULL) {
        sm_file_error(errbuf, errcap, "(null)");
        return NULL;
    }

    FILE *f = sm_file_open(path, "rb");
    if (f == NULL) {
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }
    long length = ftell(f);
    if (length < 0) {
        fclose(f);
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }

    size_t size = (size_t)length;
    uint8_t *data = (uint8_t *)malloc(size == 0 ? 1u : size);
    if (data == NULL) {
        fclose(f);
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }
    if (size > 0 && fread(data, 1, size, f) != size) {
        free(data);
        fclose(f);
        sm_file_error(errbuf, errcap, path);
        return NULL;
    }
    fclose(f);
    if (out_size != NULL) {
        *out_size = size;
    }
    return data;
}

void sm_file_free(void *data)
{
    free(data);
}

bool sm_file_write(const char *path, const void *data, size_t size,
                   char *errbuf, size_t errcap)
{
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    if (path == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write (null)");
        }
        return false;
    }
    FILE *f = sm_file_open(path, "wb");
    if (f == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write %s", path);
        }
        return false;
    }
    bool ok = size == 0 || fwrite(data, 1, size, f) == size;
    if (fclose(f) != 0) {
        ok = false;
    }
    if (!ok && errbuf != NULL && errcap > 0) {
        (void)snprintf(errbuf, errcap, "cannot write %s", path);
    }
    return ok;
}

bool sm_file_write_atomic(const char *path, const char *temp_path,
                          const void *data, size_t size, char *errbuf,
                          size_t errcap)
{
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    if (path == NULL || temp_path == NULL || path == temp_path ||
        (data == NULL && size > 0)) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write (null)");
        }
        return false;
    }
    FILE *f = sm_file_open(temp_path, "wb");
    if (f == NULL) {
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write %s", temp_path);
        }
        return false;
    }
    bool ok = size == 0 || fwrite(data, 1, size, f) == size;
    if (ok && fflush(f) != 0) {
        ok = false;
    }
    if (ok) {
#ifdef _WIN32
        if (_commit(_fileno(f)) != 0) {
            ok = false;
        }
#else
        if (fsync(fileno(f)) != 0) {
            ok = false;
        }
#endif
    }
    if (fclose(f) != 0) {
        ok = false;
    }
    if (ok) {
#ifdef _WIN32
        wchar_t wide_path[32768];
        wchar_t wide_temp[32768];
        if (!sm_file_wide_path(path, wide_path,
                               sizeof(wide_path) / sizeof(wide_path[0])) ||
            !sm_file_wide_path(temp_path, wide_temp,
                               sizeof(wide_temp) / sizeof(wide_temp[0])) ||
            !MoveFileExW(wide_temp, wide_path,
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            ok = false;
        }
#else
        if (rename(temp_path, path) != 0) {
            ok = false;
        }
#endif
    }
    if (!ok) {
        (void)remove(temp_path);
        if (errbuf != NULL && errcap > 0) {
            (void)snprintf(errbuf, errcap, "cannot write %s", path);
        }
    }
    return ok;
}
