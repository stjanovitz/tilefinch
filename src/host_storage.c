#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "store_io.h"
#include "host_scope.h"
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

/* Host-only: keep stream semantics (EOF, buffered reads, close failures)
   in libc. Callbacks and their bookkeeping always belong to the opener. */
typedef struct {
    TilefinchHostScope *owner;
    void *file;
    uint64_t length, position;
    bool failed, append;
    char buffer[1024];
} Stream;

#if defined(__APPLE__)
typedef int IoSize;
typedef int IoCount;
#else
typedef ssize_t IoSize;
typedef size_t IoCount;
#endif

static IoSize read_bytes(void *opaque, char *buf, IoCount count)
{
    Stream *s = opaque;
    if (count <= 0) return 0;
    size_t n = s->owner->storage.read(s->owner->user, s->file, s->position, buf, count);
    if (n > (size_t)count || n > INT64_MAX - s->position) {
        s->failed = true;
        errno = EIO;
        return -1;
    }
    s->position += n;
    return (IoSize)n;
}

static IoSize write_bytes(void *opaque, const char *buf, IoCount count)
{
    Stream *s = opaque;
    if (count <= 0) return 0;
    if (s->append) s->position = s->length;
    if (s->failed || (size_t)count > INT64_MAX - s->position ||
        !s->owner->storage.write(s->owner->user, s->file, s->position, buf, count)) {
        s->failed = true;
        errno = EIO;
        return -1;
    }
    s->position += count;
    if (s->position > s->length) s->length = s->position;
    return count;
}

static int64_t seek_to(void *opaque, int64_t offset, int origin)
{
    Stream *s = opaque;
    int64_t base;
    if (origin == SEEK_SET) base = 0;
    else if (origin == SEEK_END) base = s->length;
    else if (origin == SEEK_CUR) base = s->position;
    else return -1;
    if (offset < -base || offset > INT64_MAX - base) return -1;
    s->position = base + offset;
    return base + offset;
}

#if defined(__APPLE__)
static fpos_t seek_bytes(void *opaque, fpos_t pos, int origin)
{
    return seek_to(opaque, pos, origin);
}
#else
static int seek_bytes(void *opaque, off64_t *pos, int origin)
{
    int64_t next = seek_to(opaque, *pos, origin);
    if (next < 0) return -1;
    *pos = next;
    return 0;
}
#endif

static int close_stream(void *opaque)
{
    Stream *s = opaque;
    bool ok = s->owner->storage.close(s->owner->user, s->file) && !s->failed;
    budget_free(s->owner->storage_budget, s);
    if (!ok) errno = EIO;
    return ok ? 0 : -1;
}

static TilefinchStoreKind info(const char *path, uint64_t *size, uint64_t *id)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    *size = *id = 0;
    TilefinchStoreKind kind = o->storage.info(o->user, path, size, id);
    if (kind == TILEFINCH_STORE_MISSING) errno = ENOENT;
    else if (kind != TILEFINCH_STORE_FILE && kind != TILEFINCH_STORE_DIRECTORY) {
        errno = EIO;
        return TILEFINCH_STORE_ERROR;
    }
    return kind;
}

FILE *store_open(const char *path, const char *mode)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    if (!o->storage_budget) return fopen(path, mode);
    uint64_t n, id;
    TilefinchStoreKind kind = info(path, &n, &id);
    if (kind == TILEFINCH_STORE_ERROR || (kind == TILEFINCH_STORE_MISSING && mode[0] == 'r'))
        return NULL;
    if (mode[0] == 'w' && strchr(mode, 'x') != NULL && kind != TILEFINCH_STORE_MISSING) {
        errno = EEXIST;
        return NULL;
    }
    if (kind == TILEFINCH_STORE_DIRECTORY || n > INT64_MAX) { errno = EIO; return NULL; }
    Stream *s = budget_calloc_category(o->storage_budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*s));
    if (!s) { errno = ENOMEM; return NULL; }
    s->owner = o;
    s->file = o->storage.open(o->user, path, mode);
    if (!s->file) { budget_free(o->storage_budget, s); errno = EIO; return NULL; }
    s->length = (mode[0] == 'w' || kind == TILEFINCH_STORE_MISSING) ? 0 : n;
    s->append = mode[0] == 'a';
    s->position = s->append ? s->length : 0;
#if defined(__APPLE__)
    FILE *f = funopen(s, mode[0] == 'r' || strchr(mode, '+') ? read_bytes : NULL,
                      mode[0] != 'r' || strchr(mode, '+') ? write_bytes : NULL,
                      seek_bytes, close_stream);
#else
    FILE *f = fopencookie(s, mode, (cookie_io_functions_t){
        .read = read_bytes, .write = write_bytes, .seek = seek_bytes, .close = close_stream});
#endif
    if (!f) { close_stream(s); errno = EIO; return NULL; }
    if (setvbuf(f, s->buffer, _IOFBF, sizeof(s->buffer))) {
        fclose(f);
        errno = EIO;
        return NULL;
    }
    return f;
}

int store_stat(const char *path, struct stat *status)
{
    if (!tilefinch_host_scope->storage_budget) return stat(path, status);
    uint64_t n, id;
    TilefinchStoreKind k = info(path, &n, &id);
    if (k == TILEFINCH_STORE_ERROR || k == TILEFINCH_STORE_MISSING) return -1;
    if (n > INT64_MAX || (uint64_t)(off_t)n != n || (off_t)n < 0 ||
        (k == TILEFINCH_STORE_DIRECTORY && (!id || (uint64_t)(ino_t)id != id))) {
        errno = EOVERFLOW; return -1;
    }
    *status = (struct stat){.st_ino = (ino_t)id, .st_size = (off_t)n,
        .st_mode = k == TILEFINCH_STORE_DIRECTORY ? S_IFDIR : S_IFREG};
    return 0;
}

int store_mkdir(const char *path, int mode)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    if (!o->storage_budget) return mkdir(path, mode);
    uint64_t n, id;
    TilefinchStoreKind kind = info(path, &n, &id);
    if (kind == TILEFINCH_STORE_MISSING && o->storage.make_directory(o->user, path)) return 0;
    errno = (kind == TILEFINCH_STORE_DIRECTORY || kind == TILEFINCH_STORE_FILE) ? EEXIST : EIO;
    return -1;
}

int store_remove(const char *path)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    if (!o->storage_budget) return remove(path);
    uint64_t n, id;
    TilefinchStoreKind k = info(path, &n, &id);
    if (k == TILEFINCH_STORE_MISSING || k == TILEFINCH_STORE_ERROR) return -1;
    if (k == TILEFINCH_STORE_DIRECTORY) { errno = EISDIR; return -1; }
    if (o->storage.remove(o->user, path)) return 0;
    errno = EIO;
    return -1;
}

int store_unlink(const char *path)
{
    return tilefinch_host_scope->storage_budget ? store_remove(path) : unlink(path);
}

int store_rmdir(const char *path)
{
    if (!tilefinch_host_scope->storage_budget) return rmdir(path);
    errno = ENOTEMPTY;
    return -1;
}

int store_rename(const char *from, const char *to)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    if (!o->storage_budget) return rename(from, to);
    if (o->storage.rename(o->user, from, to)) return 0;
    errno = EIO;
    return -1;
}

struct StoreDirectory {
    TilefinchHostScope *owner;
    uint64_t cursor;
    struct dirent entry;
    char name[];
};

StoreDirectory *store_opendir(const char *path)
{
    TilefinchHostScope *o = tilefinch_host_scope;
    if (!o->storage_budget) return (StoreDirectory *)opendir(path);
    uint64_t n, id;
    if (info(path, &n, &id) != TILEFINCH_STORE_DIRECTORY) return NULL;
    size_t size = strlen(path) + 1;
    if (size > SIZE_MAX - sizeof(StoreDirectory)) return NULL;
    StoreDirectory *d = budget_calloc_category(o->storage_budget, BUDGET_CATEGORY_RESOURCE,
                                               1, sizeof(*d) + size);
    if (!d) { errno = ENOMEM; return NULL; }
    d->owner = o;
    memcpy(d->name, path, size);
    return d;
}

struct dirent *store_readdir(StoreDirectory *d)
{
    if (!tilefinch_host_scope->storage_budget) return readdir((DIR *)d);
    TilefinchHostScope *o = d->owner;
    char *name = d->entry.d_name;
    size_t cap = sizeof(d->entry.d_name);
    uint64_t previous = d->cursor;
    if (!o->storage.next(o->user, d->name, &d->cursor, name, cap) ||
        !memchr(name, 0, cap) || strchr(name, '/') || strchr(name, '\\') ||
        (*name && previous == d->cursor)) {
        errno = EIO;
        return NULL;
    }
    errno = 0;
    return *name ? &d->entry : NULL;
}

void store_closedir(StoreDirectory *d)
{
    if (!tilefinch_host_scope->storage_budget) (void)closedir((DIR *)d);
    else budget_free(d->owner->storage_budget, d);
}
