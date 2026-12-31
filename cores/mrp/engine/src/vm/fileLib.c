#include "./header/fileLib.h"
#include "./header/utils.h"

#include "pal.h"

#ifndef O_RAW
#define O_RAW 0
#endif

#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* Resolve a guest path through the PAL. Platforms with a real cwd return it
 * unchanged; ESP-IDF prepends the runtime root because VFS has no chdir. */
static const char *path_resolve(const char *path, char *buf, size_t buflen) {
    if (pal_path_resolve(path, buf, buflen) == 0) return buf;
    return path;
}

/* Opt-in host file trace (MRP_FILE_TRACE=1): logs guest file lookups such as
 * missing system fonts/plugins that never reach the guest-side mr_open log. */
static int file_trace_enabled(void) {
#ifdef ESP_PLATFORM
    return 0;
#else
    static int state = -1;
    if (state < 0) {
        const char *v = getenv("MRP_FILE_TRACE");
        state = (v && *v && *v != '0');
    }
    return state;
#endif
}

static void file_trace(const char *op, const char *path, int ret) {
    if (file_trace_enabled()) {
        fprintf(stderr, "[file] %-8s '%s' -> %d\n", op, path, ret);
    }
}

// mrc_open需要返回0表示失败
static struct rb_root filef_map = RB_ROOT;
static uint32_t filef_count = 0;

// mrc_findStart需要返回-1表示失败
static struct rb_root dirf_map = RB_ROOT;
static uint32_t dirf_count = 0;

int32_t my_open(const char *filename, uint32_t mode) {
    int f;
    int new_mode = 0;
    char pathbuf[PAL_PATH_MAX];

    if (mode & MR_FILE_RDONLY) new_mode = O_RDONLY;
    if (mode & MR_FILE_WRONLY) new_mode = O_WRONLY;
    if (mode & MR_FILE_RDWR) new_mode = O_RDWR;
    if (mode & MR_FILE_CREATE) new_mode |= O_CREAT;

#ifdef _WIN32
    new_mode |= O_RAW;
#endif

    const char *resolved = path_resolve(filename, pathbuf, sizeof(pathbuf));
    f = open((char *)resolved, new_mode, S_IRWXU | S_IRWXG | S_IRWXO);
    if (file_trace_enabled()) {
        fprintf(stderr, "[file] open     '%s' mode=0x%X -> %s (fd=%d)\n",
                filename, mode, f == -1 ? "FAIL" : "OK", f);
    }
    if (f == -1) {
        return 0;
    }

    filef_count++;
    uIntMap *obj = malloc(sizeof(uIntMap));
    obj->key = filef_count;
    obj->data = (void *)(intptr_t)f;
    uIntMap_insert(&filef_map, obj);
    return filef_count;
}

int32_t my_close(int32_t f) {
    uIntMap *obj = uIntMap_delete(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    if (f == filef_count) {
        filef_count--;
    }
    int fh = (int)(intptr_t)obj->data;
    free(obj);
    if (close(fh) != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_seek(int32_t f, int32_t pos, int method) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    off_t ret = lseek((int)(intptr_t)obj->data, (off_t)pos, method);
    if (ret == -1) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_read(int32_t f, void *p, uint32_t l) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    int32_t readnum = read((int)(intptr_t)obj->data, p, (size_t)l);
    if (readnum == -1) {
        return MR_FAILED;
    }
    return readnum;
}

int32_t my_write(int32_t f, void *p, uint32_t l) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    int32_t writenum = write((int)(intptr_t)obj->data, p, (size_t)l);
    if (writenum == -1) {
        return MR_FAILED;
    }
    return writenum;
}

int32_t my_rename(const char *oldname, const char *newname) {
    char oldbuf[PAL_PATH_MAX], newbuf[PAL_PATH_MAX];
    int ret = rename(path_resolve(oldname, oldbuf, sizeof(oldbuf)),
                     path_resolve(newname, newbuf, sizeof(newbuf)));
    if (file_trace_enabled()) {
        fprintf(stderr, "[file] rename   '%s' -> '%s' : %s\n", oldname, newname,
                ret == 0 ? "OK" : "FAIL");
    }
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_remove(const char *filename) {
    char pathbuf[PAL_PATH_MAX];
    int ret = remove(path_resolve(filename, pathbuf, sizeof(pathbuf)));
    file_trace("remove", filename, ret);
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_getLen(const char *filename) {
    struct stat s1;
    char pathbuf[PAL_PATH_MAX];
    int ret = stat(path_resolve(filename, pathbuf, sizeof(pathbuf)), &s1);
    if (file_trace_enabled()) {
        if (ret != 0) file_trace("getLen", filename, -1);
        else {
            fprintf(stderr, "[file] getLen   '%s' -> %ld\n", filename, (long)s1.st_size);
        }
    }
    if (ret != 0)
        return -1;
    return s1.st_size;
}

int32_t my_mkDir(const char *name) {
    int ret;
    char pathbuf[PAL_PATH_MAX];
    const char *p = path_resolve(name, pathbuf, sizeof(pathbuf));
    if (access(p, F_OK) == 0) {  //检测是否已存在
        file_trace("mkdir(ex)", name, 0);
        goto ok;
    }
#ifndef _WIN32
    ret = mkdir(p, S_IRWXU | S_IRWXG | S_IRWXO);
#else
    ret = mkdir(p);
#endif
    file_trace("mkdir", name, ret);
    if (ret != 0) {
        return MR_FAILED;
    }
ok:
    return MR_SUCCESS;
}

int32_t my_rmDir(const char *name) {
    char pathbuf[PAL_PATH_MAX];
    int ret = rmdir(path_resolve(name, pathbuf, sizeof(pathbuf)));
    file_trace("rmdir", name, ret);
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_info(const char *filename) {
    struct stat s1;
    char pathbuf[PAL_PATH_MAX];
    int ret = stat(path_resolve(filename, pathbuf, sizeof(pathbuf)), &s1);

    if (ret != 0) {
        file_trace("info", filename, MR_IS_INVALID);
        return MR_IS_INVALID;
    }
    if (s1.st_mode & S_IFDIR) {
        file_trace("info", filename, MR_IS_DIR);
        return MR_IS_DIR;
    } else if (s1.st_mode & S_IFREG) {
        file_trace("info", filename, MR_IS_FILE);
        return MR_IS_FILE;
    }
    file_trace("info", filename, MR_IS_INVALID);
    return MR_IS_INVALID;
}

int32_t my_opendir(const char *name) {
    char pathbuf[PAL_PATH_MAX];
    DIR *pDir = opendir(path_resolve(name, pathbuf, sizeof(pathbuf)));
    if (file_trace_enabled()) {
        fprintf(stderr, "[file] opendir  '%s' -> %s\n", name, pDir ? "OK" : "FAIL");
    }
    if (pDir != NULL) {
        dirf_count++;
        uIntMap *obj = malloc(sizeof(uIntMap));
        obj->key = dirf_count;
        obj->data = (void *)pDir;
        uIntMap_insert(&dirf_map, obj);
        return dirf_count;
    }
    return MR_FAILED;
}

char *my_readdir(int32_t f) {
    uIntMap *obj = uIntMap_search(&dirf_map, f);
    if (obj == NULL) {
        return NULL;
    }
    struct dirent *pDt = readdir((DIR *)obj->data); // 手册说返回的内存可能是静态分配的，不要尝试free()
    if (pDt != NULL) {
        return pDt->d_name;
    }
    return NULL;
}

int32_t my_closedir(int32_t f) {
    uIntMap *obj = uIntMap_delete(&dirf_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    if (f == dirf_count) {
        dirf_count--;
    }
    DIR *pDir = (DIR *)obj->data;
    free(obj);
    if (closedir(pDir) != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

void writeFile(const char *filename, void *data, uint32 length) {
    int fh = my_open(filename, MR_FILE_CREATE | MR_FILE_RDWR);
    int32_t wLen = 0;
    char *ptr = (char *)data;
    do {
        ptr += wLen;
        wLen = my_write(fh, ptr, length < 1000 ? length : 1000);
        if (wLen == MR_FAILED) {
            break;
        }
        length -= wLen;
    } while (length > 0);
    my_close(fh);
}

char *readFile(const char *filename) {
    int32_t len = my_getLen(filename);
    char *p = malloc(len);
    if (p == NULL) {
        return NULL;
    }
    int32_t fh = my_open(filename, MR_FILE_RDONLY);
    if (fh) {
        int32_t rLen = 0;
        char *ptr = p;
        do {
            ptr += rLen;
            rLen = my_read(fh, ptr, len);
            if (rLen == MR_FAILED) {
                free(p);
                return NULL;
            }
            len -= rLen;
        } while (len > 0);
        my_close(fh);
        return p;
    }
    return NULL;
}
