#include "tilefinch/offline_library.h"
#include "store_io.h"
#include "tilefinch/file_download.h"
#ifdef TILEFINCH_APP_PROVIDER
#include "tilefinch/ui_language.h"
#include "tilefinch/zip_install.h"
#endif

#include <errno.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "tilefinch/platform.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/utf8_encode.h"

#ifdef TILEFINCH_LIBRARY
#define OFFLINE_LIB_STORAGE_LOWER "storage"
#else
#define OFFLINE_LIB_STORAGE_LOWER "Memory Stick"
#endif

/* 6: the index holds a downloaded file. 7: a downloaded file's title is not
   printable ASCII, so its Memory Stick name differs from it; a release that
   reads at most 6 would look for that file under its title. Each is written
   only when needed, so older releases keep reading every index they can. */
#define OFFLINE_INDEX_VERSION 7u
#define OFFLINE_INDEX_FILE_VERSION 6u
#define OFFLINE_INDEX_MINIMUM_VERSION 1u
#define OFFLINE_INDEX_HEADER_BYTES 20u
#define OFFLINE_ARTICLE_NODE_LIMIT 32768u
#define OFFLINE_ARTICLE_FREE_SPACE_RESERVE (256u * 1024u)
#define OFFLINE_ORPHAN_SCAN_LIMIT 128u
#define OFFLINE_APP_BYTECODE_SCRIPT_LIMIT 8u
#define OFFLINE_APP_BYTECODE_SOURCE_LIMIT (1024u * 1024u)

#define offline_error tilefinch_format_error

static void offline_copy_utf8(char *output, size_t capacity, const char *text)
{
    if (output == NULL || capacity == 0) return;
    if (text == NULL) {
        output[0] = '\0';
        return;
    }
    size_t length = strnlen(text, capacity - 1u);
    if (length == capacity - 1u && text[length] != '\0')
        length = tilefinch_utf8_complete_prefix(text, length);
    memcpy(output, text, length);
    output[length] = '\0';
}

static bool offline_library_id_in_use(
    const OfflineLibrary *library, uint32_t id)
{
    for (size_t index = 0; index < library->count; index++)
        if (library->items[index].id == id) return true;
    return false;
}

uint32_t offline_library_allocate_id(OfflineLibrary *library)
{
    if (library == NULL || library->recovery_floor == UINT32_MAX) return 0;
    uint32_t min_id = library->recovery_floor + 1u;
    uint32_t candidate = library->next_id < min_id ? min_id : library->next_id;
    uint32_t span = UINT32_MAX - min_id;
    size_t limit = library->count + 1u;
    for (size_t step = 0; step < limit; step++) {
        if (!offline_library_id_in_use(library, candidate)) {
            library->next_id = candidate == UINT32_MAX ? min_id : candidate + 1u;
            return candidate;
        }
        if ((uint64_t) step >= (uint64_t) span) return 0;
        candidate = candidate == UINT32_MAX ? min_id : candidate + 1u;
    }
    return 0;
}

static uint64_t offline_now_unix(void)
{
    time_t now = time(NULL);
    return now > 0 ? (uint64_t) now : 0;
}

#define OFFLINE_HASH_SEED UINT32_C(2166136261)

static uint32_t offline_hash_update(uint32_t hash, const void *bytes,
                                    size_t length)
{
    const unsigned char *data = bytes;
    for (size_t index = 0; index < length; index++) {
        hash ^= data[index];
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static uint32_t offline_hash(const unsigned char *data, size_t length)
{
    return offline_hash_update(OFFLINE_HASH_SEED, data, length);
}

static bool put_u32(
    unsigned char *data, size_t capacity, size_t *used, uint32_t value)
{
    if (data == NULL || used == NULL || *used > capacity
        || capacity - *used < 4u) return false;
    for (unsigned byte = 0; byte < 4u; byte++)
        data[*used + byte] = (unsigned char) (value >> (byte * 8u));
    *used += 4u;
    return true;
}

static bool put_u64(
    unsigned char *data, size_t capacity, size_t *used, uint64_t value)
{
    return put_u32(data, capacity, used, (uint32_t) value)
        && put_u32(data, capacity, used, (uint32_t) (value >> 32));
}

static bool get_u32(
    const unsigned char *data, size_t length, size_t *used, uint32_t *value)
{
    if (data == NULL || used == NULL || value == NULL || *used > length
        || length - *used < 4u) return false;
    *value = (uint32_t) data[*used]
        | (uint32_t) data[*used + 1u] << 8
        | (uint32_t) data[*used + 2u] << 16
        | (uint32_t) data[*used + 3u] << 24;
    *used += 4u;
    return true;
}

static bool get_u64(
    const unsigned char *data, size_t length, size_t *used, uint64_t *value)
{
    uint32_t low = 0, high = 0;
    if (!get_u32(data, length, used, &low)
        || !get_u32(data, length, used, &high)) return false;
    *value = (uint64_t) low | (uint64_t) high << 32;
    return true;
}

static bool put_text(
    unsigned char *data, size_t capacity, size_t *used,
    const char *text, size_t limit)
{
    size_t length = text == NULL ? 0 : strnlen(text, limit);
    if (length >= limit || length > UINT32_MAX
        || !put_u32(data, capacity, used, (uint32_t) length)
        || *used > capacity || length > capacity - *used) return false;
    memcpy(data + *used, text, length);
    *used += length;
    return true;
}

static bool get_text(
    const unsigned char *data, size_t length, size_t *used,
    char *output, size_t capacity)
{
    uint32_t text_length = 0;
    if (!get_u32(data, length, used, &text_length)
        || text_length >= capacity || *used > length
        || text_length > length - *used) return false;
    memcpy(output, data + *used, text_length);
    output[text_length] = '\0';
    *used += text_length;
    return true;
}

static bool offline_directory_ready(const OfflineLibrary *library)
{
    if (library == NULL || library->directory[0] == '\0') return false;
    if (store_mkdir(library->directory, 0777) == 0) return true;
    return errno == EEXIST;
}

typedef enum {
    OFFLINE_PAYLOAD_MISSING,
    OFFLINE_PAYLOAD_INVALID,
    OFFLINE_PAYLOAD_PRESENT,
    OFFLINE_PAYLOAD_UNAVAILABLE
} OfflinePayloadStatus;

static OfflinePayloadStatus offline_payload_stat(
    const char *path, uint64_t *bytes)
{
    struct stat status;
    *bytes = 0;
    if (store_stat(path, &status) != 0)
        return errno == ENOENT ? OFFLINE_PAYLOAD_MISSING
                              : OFFLINE_PAYLOAD_UNAVAILABLE;
    if (!S_ISREG(status.st_mode) || status.st_size < 0)
        return OFFLINE_PAYLOAD_INVALID;
    *bytes = (uint64_t) status.st_size;
    return OFFLINE_PAYLOAD_PRESENT;
}

static OfflinePayloadStatus offline_item_payload_stat(
    const OfflineLibrary *library, uint32_t id, const char *suffix,
    uint64_t *bytes)
{
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    return offline_library_item_path(library, id, suffix, path, sizeof(path))
        ? offline_payload_stat(path, bytes) : OFFLINE_PAYLOAD_UNAVAILABLE;
}

bool offline_library_item_path(
    const OfflineLibrary *library, uint32_t id, const char *suffix,
    char *output, size_t output_size)
{
    if (library == NULL || id == 0 || suffix == NULL || output == NULL
        || output_size == 0) return false;
    int written = snprintf(
        output, output_size, "%s/%08x%s",
        library->directory, (unsigned) id, suffix);
    return written > 0 && (size_t) written < output_size;
}

static bool offline_index_path(
    const OfflineLibrary *library, const char *suffix,
    char *output, size_t output_size)
{
    int written = library == NULL || suffix == NULL ? -1 : snprintf(
        output, output_size, "%s/library.bin%s",
        library->directory, suffix);
    return written > 0 && (size_t) written < output_size;
}

void offline_library_init(
    OfflineLibrary *library, Budget *budget, const char *directory)
{
    if (library == NULL) return;
    memset(library, 0, sizeof(*library));
    library->budget = budget;
    if (directory != NULL)
        snprintf(library->directory, sizeof(library->directory), "%s",
                 directory);
    library->next_id = 1;
}

bool offline_library_fence_acquire(const OfflineLibrary *library)
{
    return library->fence_acquire != NULL && library->fence_acquire();
}

void offline_library_fence_release(const OfflineLibrary *library, bool held)
{
    if (held) library->fence_release(true);
}

/* The in-memory step of a publish or its rollback: ITEM (when not NULL)
   into SLOT and the new COUNT, under the fence. */
static void offline_index_put(OfflineLibrary *library, size_t slot,
                              const OfflineLibraryItem *item, size_t count)
{
    bool held = offline_library_fence_acquire(library);
    if (item != NULL) library->items[slot] = *item;
    library->count = count;
    offline_library_fence_release(library, held);
}

static bool offline_item_valid(const OfflineLibraryItem *item)
{
    return item != NULL && item->id != 0
        && (item->type == OFFLINE_ITEM_ARTICLE
            || item->type == OFFLINE_ITEM_VIDEO
            || item->type == OFFLINE_ITEM_WEB_APP
            || item->type == OFFLINE_ITEM_FILE)
        && item->state >= OFFLINE_ITEM_QUEUED
        && item->state <= OFFLINE_ITEM_FAILED
        && item->content_bytes <= UINT64_MAX - item->audio_bytes
        && item->content_bytes + item->audio_bytes
               <= UINT64_MAX - item->icon_bytes
        && item->downloaded_bytes
               <= item->content_bytes + item->audio_bytes + item->icon_bytes
        && item->title[0] != '\0' && item->source_url[0] != '\0'
        && strnlen(item->title, sizeof(item->title)) < sizeof(item->title)
        && strnlen(item->source_url, sizeof(item->source_url))
               < sizeof(item->source_url)
        && (item->type != OFFLINE_ITEM_FILE
            || (file_download_filename_valid(item->title)
                && file_download_url_supported(item->source_url)
                && item->content_bytes <= FILE_DOWNLOAD_LIMIT
                && item->audio_bytes == 0))
        && (item->type != OFFLINE_ITEM_VIDEO
            || (item->video_id[0] != '\0'
                && strnlen(item->video_id, sizeof(item->video_id))
                       < sizeof(item->video_id)))
        && (item->type != OFFLINE_ITEM_WEB_APP
            || (item->state == OFFLINE_ITEM_READY
                && item->content_bytes <= OFFLINE_LIBRARY_APP_DOCUMENT_LIMIT
                && item->audio_bytes <= OFFLINE_LIBRARY_APP_PACK_LIMIT
                && item->icon_bytes <= OFFLINE_LIBRARY_APP_ICON_LIMIT
                && item->resource_count
                       <= BROWSER_OFFLINE_CACHE_ENTRY_LIMIT
                && item->app_display_mode
                       < TILEFINCH_WEB_APP_DISPLAY_COUNT));
}

static bool encode_item(
    unsigned char *data, size_t capacity, size_t *used,
    const OfflineLibraryItem *item)
{
    return offline_item_valid(item)
        && put_u32(data, capacity, used, item->id)
        && put_u32(data, capacity, used, (uint32_t) item->type)
        && put_u32(data, capacity, used, (uint32_t) item->state)
        && put_u64(data, capacity, used, item->content_bytes)
        && put_u64(data, capacity, used, item->audio_bytes)
        && put_u64(data, capacity, used, item->downloaded_bytes)
        && put_u64(data, capacity, used, item->duration_ms)
        && put_u64(data, capacity, used, item->saved_at_unix)
        && put_u32(data, capacity, used, item->article_hash)
        && put_u32(data, capacity, used, item->auxiliary_hash)
        && put_u32(data, capacity, used, item->icon_hash)
        && put_u32(data, capacity, used, item->resource_count)
        && put_u32(data, capacity, used, item->icon_bytes)
        && put_u32(data, capacity, used, (uint32_t) item->width)
        && put_u32(data, capacity, used, (uint32_t) item->height)
        && put_u32(data, capacity, used, (uint32_t) item->itag)
        && put_u32(data, capacity, used, (uint32_t) item->audio_itag)
        && put_u32(data, capacity, used, item->split_streams ? 1u : 0u)
        && put_u32(data, capacity, used, item->app_theme_color)
        && put_u32(data, capacity, used, item->app_theme_alpha)
        && put_u32(data, capacity, used, item->app_display_mode)
        && put_u32(data, capacity, used,
                   item->app_theme_color_valid ? 1u : 0u)
        && put_text(data, capacity, used, item->title, sizeof(item->title))
        && put_text(
               data, capacity, used, item->source_url,
               sizeof(item->source_url))
        && put_text(
               data, capacity, used, item->video_id,
               sizeof(item->video_id))
        && put_text(
               data, capacity, used, item->failure_reason,
               sizeof(item->failure_reason));
}

static bool decode_item(
    const unsigned char *data, size_t length, size_t *used,
    uint32_t version, OfflineLibraryItem *item)
{
    uint32_t type = 0, state = 0, width = 0, height = 0;
    uint32_t itag = 0, audio_itag = 0, split = 0;
    uint32_t app_theme_color = 0, app_theme_alpha = 0;
    uint32_t app_display_mode = 0, app_theme_color_valid = 0;
    OfflineLibraryItem staged = {0};
    if (!get_u32(data, length, used, &staged.id)
        || !get_u32(data, length, used, &type)
        || !get_u32(data, length, used, &state)
        || !get_u64(data, length, used, &staged.content_bytes)
        || !get_u64(data, length, used, &staged.audio_bytes)
        || !get_u64(data, length, used, &staged.downloaded_bytes)
        || !get_u64(data, length, used, &staged.duration_ms)
        || (version >= 2u
            && !get_u64(data, length, used, &staged.saved_at_unix))
        || !get_u32(data, length, used, &staged.article_hash)
        || (version >= 4u
            && (!get_u32(data, length, used, &staged.auxiliary_hash)
                || !get_u32(data, length, used, &staged.icon_hash)
                || !get_u32(data, length, used, &staged.resource_count)
                || !get_u32(data, length, used, &staged.icon_bytes)))
        || !get_u32(data, length, used, &width)
        || !get_u32(data, length, used, &height)
        || !get_u32(data, length, used, &itag)
        || !get_u32(data, length, used, &audio_itag)
        || !get_u32(data, length, used, &split)
        || (version >= 5u
            && (!get_u32(data, length, used, &app_theme_color)
                || !get_u32(data, length, used, &app_theme_alpha)
                || !get_u32(data, length, used, &app_display_mode)
                || !get_u32(data, length, used,
                            &app_theme_color_valid)))
        || !get_text(
               data, length, used, staged.title, sizeof(staged.title))
        || !get_text(
               data, length, used, staged.source_url,
               sizeof(staged.source_url))
        || !get_text(
               data, length, used, staged.video_id,
               sizeof(staged.video_id))
        || (version >= 3u
            && !get_text(
                   data, length, used, staged.failure_reason,
                   sizeof(staged.failure_reason)))) return false;
    staged.type = (OfflineItemType) type;
    staged.state = (OfflineItemState) state;
    staged.width = (int) (int32_t) width;
    staged.height = (int) (int32_t) height;
    staged.itag = (int) (int32_t) itag;
    staged.audio_itag = (int) (int32_t) audio_itag;
    staged.split_streams = split == 1u;
    staged.app_theme_color = app_theme_color;
    staged.app_theme_alpha = (uint8_t) app_theme_alpha;
    staged.app_display_mode = (uint8_t) app_display_mode;
    staged.app_theme_color_valid = app_theme_color_valid == 1u;
    if (split > 1u || app_theme_alpha > UINT8_MAX
        || app_display_mode >= TILEFINCH_WEB_APP_DISPLAY_COUNT
        || app_theme_color_valid > 1u || !offline_item_valid(&staged))
        return false;
    *item = staged;
    return true;
}

static bool offline_library_decode_index(
    const OfflineLibrary *library, const char *suffix,
    OfflineLibrary *decoded, bool *exists, bool *newer, bool *unavailable);
static bool offline_library_decode_index_with_buffer(
    const OfflineLibrary *library, const char *suffix,
    OfflineLibrary *decoded, bool *exists, bool *newer,
    bool *unavailable, unsigned char *data);

/* library.bin.recovered holds recovery_floor as "%08x\n". Returns 1 with
   *floor set, 0 when there is none, -1 when it cannot be read, and -2 when
   it is malformed (an older one-byte marker included). */
#define OFFLINE_RECOVERY_MARKER_BYTES 9u
static int offline_recovery_marker_read(const OfflineLibrary *library,
                                        uint32_t *floor)
{
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    if (!offline_index_path(library, ".recovered", path, sizeof(path)))
        return -1;
    FILE *file = store_open(path, "rb");
    if (file == NULL) return errno == ENOENT ? 0 : -1;
    char text[OFFLINE_RECOVERY_MARKER_BYTES + 1u] = {0};
    size_t length = fread(text, 1, sizeof(text), file);
    bool failed = ferror(file) != 0;
    if (fclose(file) != 0) failed = true;
    if (failed) return -1;
    if (length != OFFLINE_RECOVERY_MARKER_BYTES
        || text[OFFLINE_RECOVERY_MARKER_BYTES - 1u] != '\n') return -2;
    uint32_t value = 0;
    for (size_t at = 0; at + 1u < OFFLINE_RECOVERY_MARKER_BYTES; at++) {
        char digit = text[at];
        unsigned nibble = digit >= '0' && digit <= '9' ? (unsigned) (digit - '0')
            : digit >= 'a' && digit <= 'f' ? (unsigned) (digit - 'a' + 10)
            : 16u;
        if (nibble == 16u) return -2;
        value = (value << 4) | nibble;
    }
    if (value == 0 || value == UINT32_MAX) return -2;
    *floor = value;
    return 1;
}

/* Persist the floor before publishing an index that relies on it. */
static bool offline_library_mark_recovered(const OfflineLibrary *library)
{
    uint32_t recorded = 0;
    if (offline_recovery_marker_read(library, &recorded) == 1
        && recorded == library->recovery_floor) return true;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    if (!offline_index_path(library, ".recovered", path, sizeof(path)))
        return false;
    /* snprintf + fwrite: fprintf would link newlib's 13 KB FILE printf. */
    char text[OFFLINE_RECOVERY_MARKER_BYTES + 1u];
    if (snprintf(text, sizeof(text), "%08x\n",
                 (unsigned) library->recovery_floor)
        != (int) OFFLINE_RECOVERY_MARKER_BYTES) return false;
    FILE *file = store_open(path, "wb");
    if (file == NULL) return false;
    bool okay = fwrite(text, 1, OFFLINE_RECOVERY_MARKER_BYTES, file)
            == OFFLINE_RECOVERY_MARKER_BYTES
        && fflush(file) == 0 && ferror(file) == 0;
    if (fclose(file) != 0) okay = false;
    return okay;
}

static bool offline_library_save_with_buffer(
    const OfflineLibrary *library, unsigned char *data)
{
    static const unsigned char magic[8] = {
        'T', 'F', 'O', 'F', 'F', '0', '1', 0
    };
    if (library == NULL || !library->loaded
        || library->count > OFFLINE_LIBRARY_ITEM_LIMIT
        || !offline_directory_ready(library)) return false;
    /* Check the current generation before touching .tmp: an I/O refusal
       must not destroy a complete staged recovery index. */
    bool primary_newer = false, primary_unavailable = false;
    bool primary_valid = offline_library_decode_index_with_buffer(
        library, "", NULL, NULL, &primary_newer, &primary_unavailable, data);
    if (primary_newer || primary_unavailable) return false;
    size_t used = OFFLINE_INDEX_HEADER_BYTES;
    uint32_t version = 5u; /* Existing libraries remain readable by old apps. */
    for (size_t index = 0; index < library->count; index++)
    {
        const OfflineLibraryItem *item = &library->items[index];
        if (item->type == OFFLINE_ITEM_FILE && version < OFFLINE_INDEX_FILE_VERSION)
            version = OFFLINE_INDEX_FILE_VERSION;
        if (item->type == OFFLINE_ITEM_FILE
            && !file_download_stored_name_valid(item->title))
            version = OFFLINE_INDEX_VERSION;
        if (!encode_item(
                data, OFFLINE_LIBRARY_INDEX_LIMIT, &used,
                &library->items[index]))
            return false;
    }
    memcpy(data, magic, sizeof(magic));
    size_t header_used = sizeof(magic);
    if (!put_u32(data, OFFLINE_INDEX_HEADER_BYTES, &header_used,
                 version)
        || !put_u32(data, OFFLINE_INDEX_HEADER_BYTES, &header_used,
                    (uint32_t) library->count)
        || !put_u32(data, OFFLINE_INDEX_HEADER_BYTES, &header_used,
                    offline_hash(
                        data + OFFLINE_INDEX_HEADER_BYTES,
                        used - OFFLINE_INDEX_HEADER_BYTES))) return false;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    char temporary[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    char backup[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    if (!offline_index_path(library, "", path, sizeof(path))
        || !offline_index_path(library, ".tmp", temporary,
                               sizeof(temporary))
        || !offline_index_path(library, ".bak", backup,
                               sizeof(backup))) return false;
    if (library->recovery_floor != 0
        && !offline_library_mark_recovered(library)) return false;
    FILE *file = store_open(temporary, "wb");
    if (file == NULL) return false;
    bool okay = fwrite(data, 1, used, file) == used
        && fflush(file) == 0 && ferror(file) == 0;
    if (fclose(file) != 0) okay = false;
    if (!okay) {
        store_remove(temporary);
        return false;
    }
    if (!primary_valid) {
        /* Recovery may have loaded .tmp or .bak because the primary is
           absent/corrupt. Preserve those known-good generations while
           publishing the normalized primary. If promotion fails, leave the
           complete .tmp for the next bounded recovery pass. */
        return tilefinch_platform_replace_file(temporary, path, NULL);
    }
    /* Keep the previous complete index as a recovery generation instead of
       creating an unprotected remove-then-rename window. */
    if (tilefinch_platform_replace_file(temporary, path, backup)) return true;
    store_remove(temporary);
    return false;
}

bool offline_library_save(const OfflineLibrary *library)
{
    if (library == NULL || library->budget == NULL) return false;
    unsigned char *data = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION,
        OFFLINE_LIBRARY_INDEX_LIMIT);
    if (data == NULL) return false;
    bool saved = offline_library_save_with_buffer(library, data);
    budget_free(library->budget, data);
    return saved;
}

static bool offline_library_decode_index_with_buffer(
    const OfflineLibrary *library, const char *suffix,
    OfflineLibrary *decoded, bool *exists, bool *newer,
    bool *unavailable, unsigned char *data)
{
    static const unsigned char magic[8] = {
        'T', 'F', 'O', 'F', 'F', '0', '1', 0
    };
    if (exists != NULL) *exists = false;
    if (newer != NULL) *newer = false;
    if (unavailable != NULL) *unavailable = false;
    if (library == NULL || suffix == NULL
        || library->directory[0] == '\0') {
        if (unavailable != NULL) *unavailable = true;
        return false;
    }
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
    if (!offline_index_path(library, suffix, path, sizeof(path))) {
        if (unavailable != NULL) *unavailable = true;
        return false;
    }
    FILE *file = store_open(path, "rb");
    if (file == NULL) {
        if (exists != NULL && errno != ENOENT) *exists = true;
        if (unavailable != NULL && errno != ENOENT) *unavailable = true;
        return false;
    }
    if (exists != NULL) *exists = true;
    size_t length = fread(data, 1, OFFLINE_LIBRARY_INDEX_LIMIT, file);
    bool read_error = ferror(file) != 0;
    int trailing = fgetc(file);
    read_error = read_error || ferror(file) != 0;
    bool okay = trailing == EOF;
    if (fclose(file) != 0) read_error = true;
    if (read_error && unavailable != NULL) *unavailable = true;
    if (!okay || length < OFFLINE_INDEX_HEADER_BYTES
        || memcmp(data, magic, sizeof(magic)) != 0) return false;
    size_t used = sizeof(magic);
    uint32_t version = 0, count = 0, checksum = 0;
    if (!get_u32(data, OFFLINE_INDEX_HEADER_BYTES, &used, &version)
        || !get_u32(data, OFFLINE_INDEX_HEADER_BYTES, &used, &count)
        || !get_u32(data, OFFLINE_INDEX_HEADER_BYTES, &used, &checksum))
        return false;
    if (version > OFFLINE_INDEX_VERSION) {
        /* A later release wrote this index. It is not damage: report it so
           the loader leaves it and every older generation alone. */
        if (newer != NULL) *newer = true;
        return false;
    }
    if (version < OFFLINE_INDEX_MINIMUM_VERSION
        || count > OFFLINE_LIBRARY_ITEM_LIMIT
        || checksum != offline_hash(
               data + OFFLINE_INDEX_HEADER_BYTES,
               length - OFFLINE_INDEX_HEADER_BYTES)) return false;
    if (decoded != NULL) {
        *decoded = *library;
        decoded->loaded = false;
        decoded->count = 0;
        decoded->next_id = 1;
    }
    uint32_t seen_ids[OFFLINE_LIBRARY_ITEM_LIMIT] = {0};
    uint32_t max_id = 0;
    used = OFFLINE_INDEX_HEADER_BYTES;
    for (size_t index = 0; index < count; index++) {
        OfflineLibraryItem item = {0};
        if (!decode_item(data, length, &used, version, &item)) return false;
        for (size_t prior = 0; prior < index; prior++)
            if (seen_ids[prior] == item.id) return false;
        seen_ids[index] = item.id;
        if (item.id > max_id) max_id = item.id;
        if (decoded != NULL) {
            decoded->items[index] = item;
            decoded->count++;
        }
    }
    if (used != length) return false;
    if (decoded != NULL) {
        uint32_t next_id = max_id == UINT32_MAX ? 1u : max_id + 1u;
        if (next_id == 0) next_id = 1u;
        for (size_t step = 0; step <= count; step++) {
            bool used_id = false;
            for (size_t prior = 0; prior < count; prior++) {
                if (seen_ids[prior] == next_id) {
                    used_id = true;
                    break;
                }
            }
            if (!used_id) break;
            next_id = next_id == UINT32_MAX ? 1u : next_id + 1u;
        }
        decoded->next_id = next_id;
        decoded->loaded = true;
    }
    return true;
}

static bool offline_library_decode_index(
    const OfflineLibrary *library, const char *suffix,
    OfflineLibrary *decoded, bool *exists, bool *newer, bool *unavailable)
{
    if (unavailable != NULL) *unavailable = false;
    if (library == NULL || library->budget == NULL) {
        if (unavailable != NULL) *unavailable = true;
        return false;
    }
    unsigned char *data = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION,
        OFFLINE_LIBRARY_INDEX_LIMIT);
    if (data == NULL) {
        if (unavailable != NULL) *unavailable = true;
        return false;
    }
    bool decoded_ok = offline_library_decode_index_with_buffer(
        library, suffix, decoded, exists, newer, unavailable, data);
    budget_free(library->budget, data);
    return decoded_ok;
}

/* A downloaded file is published under its own name, <id>-<filename>,
   which the orphan sweep cannot tell from a file somebody else put there.
   Removal first records that name in <id>.file.gone, so a power cut between
   the index save and the file's removal leaves a note the next load
   finishes. The name ends with a newline, so a torn note is ignored. */
static bool offline_write_file_tombstone(const char *path,
                                         const char *filename)
{
    FILE *file = store_open(path, "wb");
    if (file == NULL) return false;
    bool okay = fputs(filename, file) >= 0 && fputc('\n', file) != EOF
        && fflush(file) == 0 && ferror(file) == 0;
    if (fclose(file) != 0) okay = false;
    if (!okay) (void) store_remove(path);
    return okay;
}

static void offline_finish_file_tombstone(const OfflineLibrary *library,
                                          uint32_t id, const char *path)
{
    char filename[FILE_DOWNLOAD_FILENAME_LIMIT + 2u] = {0};
    FILE *file = store_open(path, "rb");
    if (file == NULL) return;
    size_t length = fread(filename, 1, sizeof(filename) - 1u, file);
    bool okay = !ferror(file) && fgetc(file) == EOF;
    (void) fclose(file);
    if (okay && length > 1u && filename[length - 1u] == '\n') {
        filename[length - 1u] = '\0';
        char published[FILE_DOWNLOAD_PATH_LIMIT];
        int written = snprintf(published, sizeof(published), "%s/%08x-%s",
                               library->directory, (unsigned) id, filename);
        if (file_download_stored_name_valid(filename) && written > 0
            && (size_t) written < sizeof(published)) {
            struct stat status;
            if (store_remove(published) != 0 && store_stat(published, &status) == 0)
                return; /* keep the note until the file is gone */
        }
    }
    (void) store_remove(path);
}

/* After a newer generation is lost, its files must not be assigned to a
   new item. Scan once for the highest id that owns a file, including
   published downloads (<id>-name); refuse an inconclusive or unbounded
   scan. */
static bool offline_highest_file_id(const OfflineLibrary *library,
                                    uint32_t *highest)
{
    *highest = 0;
    StoreDirectory *directory = store_opendir(library->directory);
    if (directory == NULL) return false;
    bool complete = false;
    for (size_t scanned = 0; scanned <= 4096u; scanned++) {
        errno = 0;
        struct dirent *entry = store_readdir(directory);
        if (entry == NULL) {
            complete = errno == 0;
            break;
        }
        if (scanned == 4096u) break;
        unsigned id = 0;
        char separator = '\0';
        if (sscanf(entry->d_name, "%8x%c", &id, &separator) != 2
            || id == 0 || (separator != '.' && separator != '-')) continue;
        if (id == UINT32_MAX) {
            (void) store_closedir(directory);
            return false;
        }
        if (id > *highest) *highest = id;
    }
    (void) store_closedir(directory);
    return complete;
}

static bool offline_library_load_with_staged(
    OfflineLibrary *library, OfflineLibrary *staged)
{
    if (library == NULL || library->directory[0] == '\0') return false;
    if (library->loaded) return true;
    static const char *candidates[] = {"", ".tmp", ".bak"};
    memset(staged, 0, sizeof(*staged));
    library->newer_format = false;
    bool any_index = false;
    bool recovered = false;
    /* Loading .tmp because the primary is absent is the end of an
       interrupted save: .tmp is the newest generation and nothing is lost.
       Only a newer generation that exists but is damaged can name files
       the loaded one does not. */
    bool lost_generation = false;
    for (size_t at = 0; at < sizeof(candidates) / sizeof(candidates[0]); at++) {
        bool exists = false;
        bool newer = false;
        bool unavailable = false;
        if (offline_library_decode_index(
                library, candidates[at], staged, &exists, &newer,
                &unavailable)) {
            recovered = at != 0;
            lost_generation = recovered && any_index;
            break;
        }
        if (newer) {
            /* Falling back past a newer generation would publish an older
               index over it and sweep the payloads only it names. */
            library->newer_format = true;
            return false;
        }
        if (unavailable) return false;
        any_index = any_index || exists;
    }
    if (!staged->loaded) {
        if (any_index) return false;
        *staged = *library;
        staged->loaded = true;
        staged->count = 0;
        staged->next_id = 1;
    }
    uint32_t floor = 0;
    int marker = offline_recovery_marker_read(library, &floor);
    if (marker == -1) return false;
    if (lost_generation || marker == -2) {
        uint32_t highest = 0;
        if (!offline_highest_file_id(staged, &highest)) return false;
        if (highest > floor) floor = highest;
    }
    if (floor == UINT32_MAX) return false;
    staged->recovery_floor = floor;
    if (floor >= staged->next_id) staged->next_id = floor + 1u;
    bool normalized = recovered;
    for (size_t index = 0; index < staged->count; index++) {
        OfflineLibraryItem *item = &staged->items[index];
        if (item->type == OFFLINE_ITEM_FILE) {
            if (item->state == OFFLINE_ITEM_DOWNLOADING) {
                item->state = OFFLINE_ITEM_PAUSED;
                normalized = true;
            }
            if (item->state != OFFLINE_ITEM_READY) continue;
            char path[FILE_DOWNLOAD_PATH_LIMIT];
            uint64_t bytes;
            /* Use the staged index for lookup before publishing it. */
            bool was_loaded = staged->loaded;
            staged->loaded = true;
            OfflinePayloadStatus payload = file_download_path(
                staged, item->id, path, sizeof(path))
                ? offline_payload_stat(path, &bytes) : OFFLINE_PAYLOAD_UNAVAILABLE;
            staged->loaded = was_loaded;
            if (payload == OFFLINE_PAYLOAD_MISSING) {
                char part[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
                uint64_t partial_bytes;
                /* READY was committed only after a complete, flushed stream.
                   Recover the final rename, never an ordinary partial stream. */
                OfflinePayloadStatus partial = offline_library_item_path(
                    staged, item->id, ".file.part", part, sizeof(part))
                    ? offline_payload_stat(part, &partial_bytes)
                    : OFFLINE_PAYLOAD_UNAVAILABLE;
                if (partial == OFFLINE_PAYLOAD_UNAVAILABLE) continue;
                if (partial == OFFLINE_PAYLOAD_PRESENT
                    && partial_bytes == item->content_bytes) {
                    /* The bytes are present, but publication may be
                       temporarily unavailable on a read-only card. */
                    payload = offline_payload_stat(path, &bytes);
                    if (payload == OFFLINE_PAYLOAD_MISSING) {
                        if (store_rename(part, path) != 0) continue;
                        payload = OFFLINE_PAYLOAD_PRESENT;
                        bytes = partial_bytes;
                    }
                }
            }
            if (payload != OFFLINE_PAYLOAD_UNAVAILABLE
                && (payload != OFFLINE_PAYLOAD_PRESENT || bytes != item->content_bytes)) {
                item->state = OFFLINE_ITEM_FAILED;
                snprintf(item->failure_reason, sizeof(item->failure_reason), "Saved file is missing or incomplete");
                normalized = true;
            }
            continue;
        }
        if (item->type != OFFLINE_ITEM_VIDEO) continue;
        if (item->state == OFFLINE_ITEM_DOWNLOADING) {
            item->state = OFFLINE_ITEM_PAUSED;
            normalized = true;
        }
        uint64_t video_final, audio_final = 0;
        OfflinePayloadStatus video = offline_item_payload_stat(
            staged, item->id, ".video.mp4", &video_final);
        OfflinePayloadStatus audio = item->split_streams
            ? offline_item_payload_stat(staged, item->id, ".audio.mp4", &audio_final)
            : OFFLINE_PAYLOAD_MISSING;
        if (video == OFFLINE_PAYLOAD_UNAVAILABLE || audio == OFFLINE_PAYLOAD_UNAVAILABLE)
            continue;
        bool complete = video == OFFLINE_PAYLOAD_PRESENT
            && video_final == item->content_bytes
            && (!item->split_streams
                || (audio == OFFLINE_PAYLOAD_PRESENT && audio_final == item->audio_bytes));
        if (item->state == OFFLINE_ITEM_READY && !complete) {
            item->state = OFFLINE_ITEM_FAILED;
            normalized = true;
        }
        if (item->state != OFFLINE_ITEM_READY) {
            uint64_t video_part, audio_part;
            if (offline_item_payload_stat(staged, item->id, ".video.part", &video_part)
                    == OFFLINE_PAYLOAD_UNAVAILABLE
                || offline_item_payload_stat(staged, item->id, ".audio.part", &audio_part)
                    == OFFLINE_PAYLOAD_UNAVAILABLE) continue;
            uint64_t recovered = video_part <= item->content_bytes
                    && audio_part <= item->audio_bytes
                    && (video_final == 0
                        || video_final == item->content_bytes)
                    && (audio_final == 0
                        || audio_final == item->audio_bytes)
                ? video_part + audio_part + video_final + audio_final : 0;
            uint64_t total = item->content_bytes + item->audio_bytes;
            if (recovered > total) recovered = 0;
            if (recovered != item->downloaded_bytes) {
                item->downloaded_bytes = recovered;
                normalized = true;
            }
        }
    }
    /* A full or write-protected card must not lock the library: without it
       nothing saved can be opened or deleted to free space. Use the
       normalized index in memory and write it on a later load or with the
       next change, which saves the whole index anyway. */
    bool save_pending = normalized && !offline_library_save(staged);
    *library = *staged;
    library->save_pending = save_pending;
    if (recovered && save_pending) {
        /* The primary still holds whatever made it unreadable. Sweeping
           now would judge orphans against an index that is not yet on the
           card, so wait until it is. */
        return true;
    }
    /* Files are named only by a fixed-width library id. A bounded lazy scan
       reclaims files left behind if power failed after file publication but
       before index promotion; unrelated files are never touched. */
    StoreDirectory *directory = store_opendir(library->directory);
    if (directory != NULL) {
        size_t scanned = 0;
        bool complete = false;
        bool kept = false;
        while (scanned++ < OFFLINE_ORPHAN_SCAN_LIMIT) {
            errno = 0;
            struct dirent *entry = store_readdir(directory);
            if (entry == NULL) {
                complete = errno == 0;
                break;
            }
            unsigned id = 0;
            char separator = '\0';
            if (sscanf(entry->d_name, "%8x%c", &id, &separator) != 2
                || id == 0 || (separator != '.' && separator != '-')
                || offline_library_find(library, id) != NULL)
                continue;
            char suffix[24] = {0};
            char tail = '\0';
            bool owned_name = sscanf(entry->d_name, "%8x%23s%c", &id,
                                     suffix, &tail) == 2;
            if (owned_name && strcmp(suffix, ".file.gone") == 0) {
                /* Written only after the user asked for the removal. */
                char note[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
                if (offline_library_item_path(library, id, ".file.gone",
                                              note, sizeof(note)))
                    offline_finish_file_tombstone(library, id, note);
                continue;
            }
            if (id <= library->recovery_floor) {
                kept = true;
                continue;
            }
            if (!owned_name) continue;
            static const char *owned[] = {
                ".article.html", ".article.tmp", ".article.bak",
                ".app.html", ".app.pack", ".app.icon",
                ".app-html.tmp", ".app-pack.tmp", ".app-icon.tmp",
                ".video.part", ".video.mp4", ".audio.part", ".audio.mp4",
                ".video.identity",
                ".file.part", ".file.meta", ".file.meta.tmp", ".file.meta.old"
            };
            bool recognized = false;
            for (size_t at = 0; at < sizeof(owned) / sizeof(owned[0]); at++)
                if (strcmp(suffix, owned[at]) == 0) recognized = true;
            if (!recognized) continue;
            char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
            int written = snprintf(
                path, sizeof(path), "%s/%s", library->directory,
                entry->d_name);
            if (written > 0 && (size_t) written < sizeof(path))
                (void) store_remove(path);
        }
        (void) store_closedir(directory);
        /* No unlisted file of the lost generation is left (removed by
           hand, or every one belonged to a listed item): any id is free
           again, and the next load sweeps without a floor. */
        char marker_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
        if (complete && !kept && (marker != 0 || library->recovery_floor != 0)
            && offline_index_path(library, ".recovered", marker_path,
                                  sizeof(marker_path))
            && (store_remove(marker_path) == 0 || errno == ENOENT))
            library->recovery_floor = 0;
    }
    return true;
}

bool offline_library_load(OfflineLibrary *library)
{
    if (library == NULL || library->budget == NULL) return false;
    if (library->loaded) {
        if (library->save_pending && offline_library_save(library))
            library->save_pending = false;
        return true;
    }
    OfflineLibrary *staged = budget_calloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, 1, sizeof(*staged));
    if (staged == NULL) return false;
    bool loaded = offline_library_load_with_staged(library, staged);
    budget_free(library->budget, staged);
    return loaded;
}

const OfflineLibraryItem *offline_library_find(
    const OfflineLibrary *library, uint32_t id)
{
    if (library == NULL || !library->loaded || id == 0) return NULL;
    for (size_t index = 0; index < library->count; index++)
        if (library->items[index].id == id) return &library->items[index];
    return NULL;
}

OfflineLibraryItem *offline_library_find_mutable(
    OfflineLibrary *library, uint32_t id)
{
    return (OfflineLibraryItem *) offline_library_find(library, id);
}

static bool write_output(FILE *file, const unsigned char *data, size_t length,
                         uint32_t *hash, size_t *bytes)
{
    if (file == NULL || (data == NULL && length != 0)
        || hash == NULL || bytes == NULL
        || *bytes > OFFLINE_LIBRARY_ARTICLE_LIMIT
        || length > OFFLINE_LIBRARY_ARTICLE_LIMIT - *bytes) return false;
    size_t written = 0;
    while (written < length) {
        size_t chunk = length - written;
        if (chunk > 16u * 1024u) chunk = 16u * 1024u;
        if (fwrite(data + written, 1, chunk, file) != chunk) return false;
        for (size_t at = 0; at < chunk; at++) {
            *hash ^= data[written + at];
            *hash *= UINT32_C(16777619);
        }
        written += chunk;
        *bytes += chunk;
        if (written < length
            && !tilefinch_platform_cooperate(
                   "offline-article-write", *bytes)) return false;
    }
    return true;
}

static bool write_escaped(FILE *file, const char *text, bool attribute,
                          uint32_t *hash, size_t *bytes)
{
    if (file == NULL || text == NULL || hash == NULL || bytes == NULL)
        return false;
    const unsigned char *at = (const unsigned char *) text;
    const unsigned char *span = at;
    for (; *at != 0; at++) {
        const char *replacement = NULL;
        if (*at == '&') replacement = "&amp;";
        else if (*at == '<') replacement = "&lt;";
        else if (*at == '>') replacement = "&gt;";
        else if (attribute && *at == '"') replacement = "&quot;";
        if (replacement == NULL) continue;
        if (!write_output(file, span, (size_t) (at - span), hash, bytes)
            || !write_output(
                file, (const unsigned char *) replacement,
                strlen(replacement), hash, bytes)) return false;
        span = at + 1u;
    }
    return write_output(file, span, (size_t) (at - span), hash, bytes);
}

static bool write_escaped_bytes(
    FILE *file, const unsigned char *text, size_t text_length,
    uint32_t *hash, size_t *bytes, bool *have_content)
{
    if (file == NULL || (text == NULL && text_length != 0)
        || hash == NULL || bytes == NULL) return false;
    size_t span = 0;
    for (size_t at = 0; at < text_length; at++) {
        const char *replacement = NULL;
        if (text[at] == '&') replacement = "&amp;";
        else if (text[at] == '<') replacement = "&lt;";
        else if (text[at] == '>') replacement = "&gt;";
        if (replacement != NULL) {
            if (!write_output(file, text + span, at - span, hash, bytes)
                || !write_output(
                    file, (const unsigned char *) replacement,
                    strlen(replacement), hash, bytes)) return false;
            span = at + 1u;
        }
        if (have_content != NULL
            && text[at] != ' ' && text[at] != '\t'
            && text[at] != '\r' && text[at] != '\n')
            *have_content = true;
    }
    return write_output(
        file, text_length == span ? NULL : text + span,
        text_length - span, hash, bytes);
}

static bool offline_node_name_is(lxb_dom_node_t *node, const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    size_t wanted_length = strlen(wanted);
    return name != NULL && length == wanted_length
        && memcmp(name, wanted, length) == 0;
}

static bool offline_reader_hidden(lxb_dom_node_t *node)
{
    static const char *names[] = {
        "script", "style", "noscript", "nav", "aside", "footer", "form"
    };
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    if (name == NULL) return false;
    for (size_t at = 0; at < sizeof(names) / sizeof(names[0]); at++)
        if (strlen(names[at]) == length
            && memcmp(name, names[at], length) == 0) return true;
    return false;
}

static const char *offline_reader_open_tag(lxb_dom_node_t *node)
{
    if (offline_node_name_is(node, "p")) return "<p>";
    if (offline_node_name_is(node, "h1")
        || offline_node_name_is(node, "h2")) return "<h2>";
    if (offline_node_name_is(node, "h3")
        || offline_node_name_is(node, "h4")
        || offline_node_name_is(node, "h5")
        || offline_node_name_is(node, "h6")) return "<h3>";
    if (offline_node_name_is(node, "blockquote")) return "<blockquote>";
    if (offline_node_name_is(node, "pre")) return "<pre>";
    if (offline_node_name_is(node, "ul")) return "<ul>";
    if (offline_node_name_is(node, "ol")) return "<ol>";
    if (offline_node_name_is(node, "li")) return "<li>";
    if (offline_node_name_is(node, "br")) return "<br>";
    return NULL;
}

static const char *offline_reader_close_tag(lxb_dom_node_t *node)
{
    if (offline_node_name_is(node, "p")) return "</p>";
    if (offline_node_name_is(node, "h1")
        || offline_node_name_is(node, "h2")) return "</h2>";
    if (offline_node_name_is(node, "h3")
        || offline_node_name_is(node, "h4")
        || offline_node_name_is(node, "h5")
        || offline_node_name_is(node, "h6")) return "</h3>";
    if (offline_node_name_is(node, "blockquote")) return "</blockquote>";
    if (offline_node_name_is(node, "pre")) return "</pre>";
    if (offline_node_name_is(node, "ul")) return "</ul>";
    if (offline_node_name_is(node, "ol")) return "</ol>";
    if (offline_node_name_is(node, "li")) return "</li>";
    return NULL;
}

static lxb_dom_node_t *offline_reader_root(PocDocument *document)
{
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL) return NULL;
    lxb_dom_node_t *fallback_main = NULL;
    lxb_dom_node_t *node = body;
    lxb_dom_node_t *boundary = body->parent;
    size_t visited = 0;
    while (node != NULL && node != boundary) {
        if (++visited > OFFLINE_ARTICLE_NODE_LIMIT) return NULL;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (offline_node_name_is(node, "article")) return node;
            if (fallback_main == NULL && offline_node_name_is(node, "main"))
                fallback_main = node;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != boundary && node->next == NULL)
            node = node->parent;
        if (node != NULL && node != boundary) node = node->next;
    }
    return fallback_main == NULL ? body : fallback_main;
}

static bool write_reader_subtree(
    FILE *file, lxb_dom_node_t *root, uint32_t *hash, size_t *bytes,
    bool *have_content)
{
    if (file == NULL || root == NULL) return false;
    lxb_dom_node_t *boundary = root->parent;
    lxb_dom_node_t *node = root;
    size_t hidden_depth = 0;
    size_t visited = 0;
    while (node != NULL && node != boundary) {
        if (++visited > OFFLINE_ARTICLE_NODE_LIMIT
            || ((visited & 127u) == 0
                && !tilefinch_platform_cooperate(
                       "offline-article", visited))) return false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (offline_reader_hidden(node)) hidden_depth++;
            const char *opening = hidden_depth == 0
                ? offline_reader_open_tag(node) : NULL;
            if (opening != NULL
                && !write_output(
                    file, (const unsigned char *) opening,
                    strlen(opening), hash, bytes)) return false;
        } else if (node->type == LXB_DOM_NODE_TYPE_TEXT
                   && hidden_depth == 0) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            if (text != NULL && length != 0
                && !write_escaped_bytes(
                       file, (const unsigned char *) text, length,
                       hash, bytes, have_content)) return false;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                bool hidden = offline_reader_hidden(node);
                const char *closing = hidden_depth == 0
                    ? offline_reader_close_tag(node) : NULL;
                if (closing != NULL
                    && !write_output(
                        file, (const unsigned char *) closing,
                        strlen(closing), hash, bytes)) return false;
                if (hidden) hidden_depth--;
            }
            if (node == root) return true;
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary) return true;
        }
    }
    return true;
}

static bool write_hashed(
    FILE *file, const char *text, uint32_t *hash, size_t *bytes)
{
    size_t length = strlen(text);
    if (*bytes > OFFLINE_LIBRARY_ARTICLE_LIMIT
        || length > OFFLINE_LIBRARY_ARTICLE_LIMIT - *bytes
        || fwrite(text, 1, length, file) != length) return false;
    *bytes += length;
    for (size_t index = 0; index < length; index++) {
        *hash ^= (unsigned char) text[index];
        *hash *= UINT32_C(16777619);
    }
    return true;
}

static bool offline_article_file_matches(
    const char *path, uint64_t expected_bytes, uint32_t expected_hash,
    bool *unavailable)
{
    *unavailable = false;
    if (path == NULL || expected_bytes == 0
        || expected_bytes > OFFLINE_LIBRARY_ARTICLE_LIMIT) return false;
    FILE *file = store_open(path, "rb");
    if (file == NULL) {
        *unavailable = errno != ENOENT;
        return false;
    }
    unsigned char chunk[4096];
    uint64_t remaining = expected_bytes;
    uint32_t hash = UINT32_C(2166136261);
    bool okay = true;
    while (remaining != 0) {
        size_t wanted = remaining < sizeof(chunk)
            ? (size_t) remaining : sizeof(chunk);
        size_t read = fread(chunk, 1, wanted, file);
        if (read != wanted) {
            okay = false;
            break;
        }
        for (size_t at = 0; at < read; at++) {
            hash ^= chunk[at];
            hash *= UINT32_C(16777619);
        }
        remaining -= read;
    }
    if (okay) okay = fgetc(file) == EOF && hash == expected_hash;
    *unavailable = ferror(file) != 0;
    if (fclose(file) != 0) *unavailable = true;
    return okay && !*unavailable;
}

bool offline_library_save_article(
    OfflineLibrary *library, PocDocument *document, const char *source_url,
    uint32_t *saved_id, char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (library == NULL || document == NULL || source_url == NULL
        || source_url[0] == '\0' || strlen(source_url) >= OFFLINE_LIBRARY_URL_LIMIT
        || !offline_library_load(library)) {
        offline_error(error, error_size, "offline article input is invalid");
        return false;
    }
    const char *title = document->title == NULL || document->title[0] == '\0'
        ? "Saved article" : document->title;
    lxb_dom_node_t *reader_root = offline_reader_root(document);
    if (reader_root == NULL) {
        offline_error(error, error_size, "article structure exceeds the save bound");
        return false;
    }
    size_t slot = library->count;
    for (size_t index = 0; index < library->count; index++) {
        if (library->items[index].type == OFFLINE_ITEM_ARTICLE
            && strcmp(library->items[index].source_url, source_url) == 0) {
            slot = index;
            break;
        }
    }
    if (slot == library->count
        && library->count >= OFFLINE_LIBRARY_ITEM_LIMIT) {
        offline_error(
            error, error_size,
            "offline library is full; delete its oldest saved item");
        return false;
    }
    bool replacing = slot < library->count;
    uint32_t previous_next_id = library->next_id;
    uint32_t id = replacing
        ? library->items[slot].id : offline_library_allocate_id(library);
    if (id == 0) {
        offline_error(error, error_size, "offline library has no free identifier");
        return false;
    }
    OfflineLibraryItem previous = {0};
    if (replacing) previous = library->items[slot];
    if (!offline_directory_ready(library)) {
        library->next_id = previous_next_id;
        offline_error(error, error_size, "offline directory is unavailable");
        return false;
    }
    uint64_t free_bytes = 0;
    if (!tilefinch_platform_query_free_space(
            library->directory, &free_bytes)) {
        library->next_id = previous_next_id;
        offline_error(error, error_size,
                      "free " OFFLINE_LIB_STORAGE_LOWER " space is unavailable");
        return false;
    }
    if (free_bytes < OFFLINE_LIBRARY_ARTICLE_LIMIT
                         + OFFLINE_ARTICLE_FREE_SPACE_RESERVE) {
        library->next_id = previous_next_id;
        offline_error(error, error_size,
                      "not enough free " OFFLINE_LIB_STORAGE_LOWER " space");
        return false;
    }
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char temporary[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char backup[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(
            library, id, ".article.html", path, sizeof(path))
        || !offline_library_item_path(
            library, id, ".article.tmp", temporary, sizeof(temporary))
        || !offline_library_item_path(
            library, id, ".article.bak", backup, sizeof(backup))) {
        library->next_id = previous_next_id;
        return false;
    }
    FILE *file = store_open(temporary, "wb");
    if (file == NULL) {
        library->next_id = previous_next_id;
        offline_error(error, error_size, "article file could not be opened");
        return false;
    }
    uint32_t hash = UINT32_C(2166136261);
    size_t bytes = 0;
    bool have_content = false;
    bool okay = write_hashed(
            file, "<!doctype html><meta name=viewport content=\"width=device-width\">"
                  "<style>body{font:17px/1.55 sans-serif;max-width:42em;margin:auto;"
                  "padding:14px;background:#faf8f2;color:#202020}h1{font-size:24px;"
                  "line-height:1.2}h2{font-size:21px;margin:1.2em 0 .35em}"
                  "h3{font-size:18px;margin:1em 0 .3em}p{margin:.65em 0}"
                  "blockquote{border-left:3px solid #aaa;margin:1em 0;padding-left:12px}"
                  "a{color:#0645ad}pre{white-space:pre-wrap;font:inherit}"
                  "li{margin:.25em 0}</style><main><h1>", &hash, &bytes)
        && write_escaped(file, title, false, &hash, &bytes)
        && write_hashed(file, "</h1><p><a href=\"", &hash, &bytes)
        && write_escaped(file, source_url, true, &hash, &bytes)
        && write_hashed(file, "\">Original article</a></p>", &hash, &bytes)
        && write_reader_subtree(
               file, reader_root, &hash, &bytes, &have_content)
        && write_hashed(file, "</main>", &hash, &bytes)
        && fflush(file) == 0 && ferror(file) == 0;
    if (fclose(file) != 0) okay = false;
    if (!okay || !have_content) {
        store_remove(temporary);
        library->next_id = previous_next_id;
        offline_error(error, error_size, "article exceeded storage or write bound");
        return false;
    }
    bool unavailable = false;
    bool prior_primary_valid = replacing && offline_article_file_matches(
        path, previous.content_bytes, previous.article_hash, &unavailable);
    if (unavailable) {
        store_remove(temporary);
        library->next_id = previous_next_id;
        offline_error(error, error_size, "prior article could not be read");
        return false;
    }
    /* A valid prior article is kept as the backup beside the prior index
       generation; an invalid one is simply replaced. */
    bool backed_up = prior_primary_valid;
    if (!tilefinch_platform_replace_file(
            temporary, path, backed_up ? backup : NULL)) {
        store_remove(temporary);
        library->next_id = previous_next_id;
        offline_error(error, error_size, "article could not be published");
        return false;
    }
    OfflineLibraryItem replacement = {
        .id = id,
        .type = OFFLINE_ITEM_ARTICLE,
        .state = OFFLINE_ITEM_READY,
        .content_bytes = bytes,
        .article_hash = hash,
        .saved_at_unix = offline_now_unix()
    };
    offline_copy_utf8(replacement.title, sizeof(replacement.title), title);
    snprintf(replacement.source_url, sizeof(replacement.source_url), "%s",
             source_url);
    size_t count = library->count;
    offline_index_put(library, slot, &replacement,
                      replacing ? count : count + 1u);
    if (!offline_library_save(library)) {
        offline_index_put(library, slot, replacing ? &previous : NULL,
                          count);
        library->next_id = previous_next_id;
        store_remove(path);
        if (backed_up) (void) store_rename(backup, path);
        offline_error(error, error_size, "offline index could not be saved");
        return false;
    }
    /* Preserve the prior article beside the prior index generation. */
    if (saved_id != NULL) *saved_id = id;
    return true;
}

bool offline_library_read_article(
    const OfflineLibrary *library, Budget *budget, uint32_t id,
    char **html, size_t *length, char *error, size_t error_size)
{
    if (html != NULL) *html = NULL;
    if (length != NULL) *length = 0;
    const OfflineLibraryItem *item = offline_library_find(library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_ARTICLE
        || item->state != OFFLINE_ITEM_READY || budget == NULL
        || html == NULL || length == NULL
        || item->content_bytes == 0
        || item->content_bytes > OFFLINE_LIBRARY_ARTICLE_LIMIT
        || item->content_bytes > SIZE_MAX - 1u) {
        offline_error(error, error_size, "saved article is unavailable");
        return false;
    }
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    size_t size = (size_t) item->content_bytes;
    char *data = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, size + 1u);
    bool okay = false;
    static const char *suffixes[] = {".article.html", ".article.bak"};
    for (size_t at = 0; data != NULL
         && at < sizeof(suffixes) / sizeof(suffixes[0]); at++) {
        if (!offline_library_item_path(
                library, id, suffixes[at], path, sizeof(path))) continue;
        FILE *file = store_open(path, "rb");
        if (file == NULL) continue;
        okay = fread(data, 1, size, file) == size
            && fgetc(file) == EOF && !ferror(file);
        if (fclose(file) != 0) okay = false;
        if (okay) {
            data[size] = '\0';
            okay = offline_hash((const unsigned char *) data, size)
                == item->article_hash;
        }
        if (okay) break;
    }
    if (!okay) {
        budget_free(budget, data);
        offline_error(error, error_size, "saved article failed integrity checks");
        return false;
    }
    *html = data;
    *length = size;
    return true;
}

typedef struct {
    Budget *budget;
    unsigned char *data;
    size_t length;
    size_t capacity;
    size_t limit;
} OfflineBlob;

static bool offline_blob_reserve(OfflineBlob *blob, size_t extra)
{
    if (blob == NULL || extra > blob->limit - blob->length) return false;
    size_t needed = blob->length + extra;
    if (needed <= blob->capacity) return true;
    size_t capacity = blob->capacity == 0 ? 4096u : blob->capacity;
    while (capacity < needed) {
        size_t grown = capacity + capacity / 2u;
        if (grown <= capacity || grown > blob->limit) grown = blob->limit;
        capacity = grown;
        if (capacity < needed && capacity == blob->limit) return false;
    }
    unsigned char *resized = budget_realloc_category(
        blob->budget, BUDGET_CATEGORY_SESSION, blob->data, capacity);
    if (resized == NULL) return false;
    blob->data = resized;
    blob->capacity = capacity;
    return true;
}

static bool offline_blob_bytes(OfflineBlob *blob, const void *bytes,
                               size_t length)
{
    if ((bytes == NULL && length != 0) || !offline_blob_reserve(blob, length))
        return false;
    memcpy(blob->data + blob->length, bytes, length);
    blob->length += length;
    return true;
}

static lxb_status_t offline_document_receive(
    const lxb_char_t *data, size_t length, void *opaque)
{
    return offline_blob_bytes(opaque, data, length)
        ? LXB_STATUS_OK : LXB_STATUS_ERROR_MEMORY_ALLOCATION;
}

/* An installed app's resource pack is streamed rather than assembled in
   memory. While the page being installed is live, every source body (and any
   runtime classic-script bytecode) the pack carries is already resident in
   the session cache; a second in-memory copy plus its growth reallocations
   used to cost roughly twice the pack again at install time. The sink only
   measures and hashes for a preview, and also writes when it has a file. */
typedef struct {
    FILE *file;
    uint32_t hash;
    size_t length;
    size_t limit;
} OfflinePackSink;

static bool offline_sink_bytes(OfflinePackSink *sink, const void *bytes,
                               size_t length)
{
    if (sink == NULL || (bytes == NULL && length != 0)
        || sink->length > sink->limit || length > sink->limit - sink->length)
        return false;
    if (length == 0) return true;
    if (sink->file != NULL
        && fwrite(bytes, 1, length, sink->file) != length) return false;
    sink->hash = offline_hash_update(sink->hash, bytes, length);
    sink->length += length;
    return true;
}

static bool offline_sink_u32(OfflinePackSink *sink, uint32_t value)
{
    unsigned char bytes[4];
    size_t used = 0;
    return put_u32(bytes, sizeof(bytes), &used, value)
        && offline_sink_bytes(sink, bytes, sizeof(bytes));
}

static bool offline_sink_text(OfflinePackSink *sink, const char *text,
                              size_t limit)
{
    size_t length = text == NULL ? 0 : strnlen(text, limit);
    return length < limit && length <= UINT32_MAX
        && offline_sink_u32(sink, (uint32_t) length)
        && offline_sink_bytes(sink, text, length);
}

static bool offline_pack_view(OfflinePackSink *sink,
                              const BrowserOfflineCacheView *view)
{
    const TilefinchResourceGrant *grant = &view->resource_grant;
    return view->length <= UINT32_MAX
        && view->classic_script_bytecode_length <= UINT32_MAX
        && offline_sink_u32(sink, (uint32_t) view->kind)
        && offline_sink_u32(sink, (uint32_t) view->length)
        && offline_sink_u32(
               sink, (uint32_t) view->classic_script_bytecode_length)
        && offline_sink_u32(
               sink, view->classic_script_bytecode_length == 0
                   ? 0u : TILEFINCH_QUICKJS_BYTECODE_ABI)
        && offline_sink_text(sink, view->url, OFFLINE_LIBRARY_URL_LIMIT)
        && offline_sink_text(sink, view->content_type, 128u)
        && offline_sink_text(sink, view->response_url,
                             OFFLINE_LIBRARY_URL_LIMIT)
        && offline_sink_text(sink, view->response_referrer_policy, 128u)
        && offline_sink_u32(sink, (uint32_t) grant->destination)
        && offline_sink_u32(sink, (uint32_t) grant->mode)
        && offline_sink_u32(sink, (uint32_t) grant->credentials)
        && offline_sink_u32(sink, (uint32_t) grant->corp)
        && offline_sink_u32(sink, grant->initiator_opaque ? 1u : 0u)
        && offline_sink_u32(sink, grant->final_same_origin ? 1u : 0u)
        && offline_sink_u32(sink, grant->final_same_site ? 1u : 0u)
        && offline_sink_u32(sink, grant->cors_validated ? 1u : 0u)
        && offline_sink_u32(sink, grant->nosniff ? 1u : 0u)
        && offline_sink_u32(sink, grant->mime_validated ? 1u : 0u)
        && offline_sink_u32(sink, (uint32_t) view->module_credentials)
        && offline_sink_u32(sink, view->module_cors_validated ? 1u : 0u)
        && offline_sink_u32(sink,
                            view->module_redirect_origin_tainted ? 1u : 0u)
        && offline_sink_u32(sink,
                            view->module_javascript_mime_validated ? 1u : 0u)
        && offline_sink_bytes(sink, view->data, view->length)
        && offline_sink_bytes(
               sink, view->classic_script_bytecode,
               view->classic_script_bytecode_length);
}

static bool offline_write_blob(const OfflineLibrary *library, uint32_t id,
                               const char *suffix, const OfflineBlob *blob)
{
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(library, id, suffix, path, sizeof(path)))
        return false;
    FILE *file = store_open(path, "wb");
    bool okay = file != NULL
        && fwrite(blob->data, 1, blob->length, file) == blob->length
        && fflush(file) == 0 && ferror(file) == 0;
    if (file != NULL && fclose(file) != 0) okay = false;
    if (!okay) (void) store_remove(path);
    return okay;
}

static void offline_remove_app_payloads(const OfflineLibrary *library,
                                        uint32_t id)
{
    static const char *suffixes[] = {
        ".app.html", ".app.pack", ".app.icon",
        ".app-html.tmp", ".app-pack.tmp", ".app-icon.tmp"
    };
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    for (size_t at = 0; at < sizeof(suffixes) / sizeof(suffixes[0]); at++)
        if (offline_library_item_path(
                library, id, suffixes[at], path, sizeof(path)))
            (void) store_remove(path);
}

typedef struct {
    OfflineBlob html;
    /* Borrowed from the session cache between collect and stream; nothing
       in between may mutate that cache. */
    BrowserOfflineCacheView views[BROWSER_OFFLINE_CACHE_ENTRY_LIMIT];
    size_t resource_count;
    size_t resource_bytes;
    size_t pack_length;
    uint32_t pack_hash;
    size_t classic_scripts;
    size_t bytecode_scripts;
    bool cancelled;
} OfflineAppSnapshot;

/* Compiler artifacts a preview produced, keyed by the exact source, so the
   confirming install publishes them instead of compiling again. */
typedef struct {
    char *url;
    uint64_t source_hash;
    size_t source_length;
    unsigned char *bytecode;
    size_t length;
} OfflineStagedScript;

struct OfflineAppStagedBytecode {
    size_t count;
    OfflineStagedScript scripts[OFFLINE_APP_BYTECODE_SCRIPT_LIMIT];
};

void offline_library_discard_staged(OfflineLibrary *library)
{
    if (library == NULL || library->staged == NULL) return;
    for (size_t at = 0; at < library->staged->count; at++) {
        budget_free(library->budget, library->staged->scripts[at].url);
        budget_free(library->budget, library->staged->scripts[at].bytecode);
    }
    budget_free(library->budget, library->staged);
    library->staged = NULL;
}

static OfflineStagedScript *offline_staged_find(
    OfflineLibrary *library, const BrowserOfflineCacheView *view,
    uint64_t source_hash)
{
    OfflineAppStagedBytecode *staged = library->staged;
    for (size_t at = 0; staged != NULL && at < staged->count; at++) {
        OfflineStagedScript *script = &staged->scripts[at];
        if (script->source_length == view->length
            && script->source_hash == source_hash
            && strcmp(script->url, view->url) == 0) return script;
    }
    return NULL;
}

static bool offline_classic_script(const BrowserOfflineCacheView *view)
{
    return view->kind == BROWSER_OFFLINE_CACHE_RESOURCE
        && view->resource_grant.destination == TILEFINCH_DESTINATION_SCRIPT
        && script_module_mime_type_allowed(view->content_type);
}

static bool offline_compile_candidate(
    const BrowserOfflineCacheView *view, bool compile_missing_bytecode)
{
    return compile_missing_bytecode
        && (view->classic_script_bytecode == NULL
            || view->classic_script_bytecode_length == 0)
        && offline_classic_script(view);
}

/* A TFAPP01 pack opens with this magic, its version and its record count. */
static const unsigned char offline_app_pack_magic[8] = {
    'T','F','A','P','P','0','1',0
};
#define OFFLINE_APP_PACK_VERSION 2u

static bool offline_pack_begin(OfflinePackSink *sink, uint32_t count)
{
    return offline_sink_bytes(sink, offline_app_pack_magic,
                              sizeof(offline_app_pack_magic))
        && offline_sink_u32(sink, OFFLINE_APP_PACK_VERSION)
        && offline_sink_u32(sink, count);
}

/* The bytecode a pack being written carries, for installation and
   recompile alike: up to OFFLINE_APP_BYTECODE_SCRIPT_LIMIT scripts compiled
   from at most OFFLINE_APP_BYTECODE_SOURCE_LIMIT of source, and at most
   OFFLINE_LIBRARY_APP_BYTECODE_LIMIT of bytecode in all. */
typedef struct {
    size_t bytecode_bytes;
    size_t compiled_source;
    size_t compiled_scripts;
    /* The progress denominator; grows if more scripts compile. */
    unsigned total;
} OfflinePackBytecode;

/* Whether an artifact already in hand still fits the pack. */
static bool offline_pack_bytecode_fits(const OfflinePackBytecode *state,
                                       size_t length)
{
    return length != 0
        && length <= OFFLINE_LIBRARY_APP_BYTECODE_LIMIT
               - state->bytecode_bytes;
}

/* Whether `view` gets compiled bytecode in this pack; counts it if so. */
static bool offline_pack_bytecode_admit(OfflinePackBytecode *state,
                                        const BrowserOfflineCacheView *view,
                                        bool compile_missing_bytecode)
{
    if (!offline_compile_candidate(view, compile_missing_bytecode)
        || state->bytecode_bytes >= OFFLINE_LIBRARY_APP_BYTECODE_LIMIT
        || state->compiled_scripts >= OFFLINE_APP_BYTECODE_SCRIPT_LIMIT
        || view->length
               > OFFLINE_APP_BYTECODE_SOURCE_LIMIT - state->compiled_source)
        return false;
    state->compiled_scripts++;
    state->compiled_source += view->length;
    return true;
}

/* Reports progress and yields, then compiles an admitted script into what
   the pack has left. The view carries the bytecode when it compiled (the
   caller frees *compiled); false when the user cancelled at the yield. */
static bool offline_pack_bytecode_compile(OfflineLibrary *library,
                                          OfflinePackBytecode *state,
                                          BrowserOfflineCacheView *view,
                                          unsigned char **compiled)
{
    if (state->compiled_scripts > state->total)
        state->total = (unsigned) state->compiled_scripts;
    if (library->progress != NULL)
        library->progress(library->progress_context,
                          (unsigned) state->compiled_scripts, state->total);
    if (!tilefinch_platform_cooperate("offline-app-compile",
                                      state->compiled_scripts))
        return false;
    library->script_compiles++;
    size_t compiled_length = 0;
    if (script_compile_classic_bytecode(
            library->budget, (const char *) view->data, view->length,
            view->url,
            OFFLINE_LIBRARY_APP_BYTECODE_LIMIT - state->bytecode_bytes,
            compiled, &compiled_length)) {
        view->classic_script_bytecode = *compiled;
        view->classic_script_bytecode_length = compiled_length;
    }
    return true;
}

static void offline_app_snapshot_destroy(
    OfflineLibrary *library, OfflineAppSnapshot *snapshot)
{
    if (library == NULL || snapshot == NULL) return;
    budget_free(library->budget, snapshot->html.data);
    memset(snapshot, 0, sizeof(*snapshot));
}

/* Serialize the document and select the app's same-origin responses. The
   selection can only contain what the session cache holds; the preview
   first downloads again the declared scripts and stylesheets it evicted
   (psp_offline_store.c). The package limit is
   OFFLINE_LIBRARY_APP_RESOURCE_LIMIT. */
static bool offline_app_snapshot_collect(
    OfflineLibrary *library, PocDocument *document, BrowserSession *session,
    const char *source_url, OfflineAppSnapshot *snapshot,
    char *error, size_t error_size)
{
    if (library == NULL || document == NULL || session == NULL
        || source_url == NULL || snapshot == NULL) return false;
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->html = (OfflineBlob) {
        .budget = library->budget,
        .limit = OFFLINE_LIBRARY_APP_DOCUMENT_LIMIT
    };
    bool complete = false;
    snapshot->resource_count =
        browser_session_cache_collect_offline_same_origin(
            session, source_url, snapshot->views,
            BROWSER_OFFLINE_CACHE_ENTRY_LIMIT,
            OFFLINE_LIBRARY_APP_RESOURCE_LIMIT, &snapshot->resource_bytes,
            &complete);
    if (!complete) {
        offline_error(error, error_size,
                      "app resources exceed the offline package bound");
        return false;
    }
    if (lxb_html_serialize_tree_cb(
            lxb_dom_interface_node(document->html),
            offline_document_receive, &snapshot->html) != LXB_STATUS_OK
        || snapshot->html.length == 0) {
        offline_error(error, error_size,
                      "offline app exceeded snapshot bounds");
        offline_app_snapshot_destroy(library, snapshot);
        return false;
    }
    return true;
}

/* Emit the TFAPP01 v2 pack for the collected responses into `file` (or
   only measure and hash it when `file` is NULL). Missing classic-script
   bytecode is compiled one script at a time; each artifact is released as
   soon as it has been emitted, except that a preview (no file) keeps it in
   library->staged for the install that confirms it, and an install
   publishes a staged artifact instead of compiling again. */
static bool offline_app_snapshot_stream(
    OfflineLibrary *library, OfflineAppSnapshot *snapshot,
    bool compile_missing_bytecode, FILE *file)
{
    OfflinePackSink sink = {
        .file = file, .hash = OFFLINE_HASH_SEED,
        .limit = OFFLINE_LIBRARY_APP_PACK_LIMIT
    };
    /* Bytecode is an optional accelerator with its own budget. It is no
       longer clipped to the live-cache preference minus the captured
       sources: launch admits the package's whole working set regardless of
       that preference (offline_library_read_web_app). */
    OfflinePackBytecode bytecode = {0};
    for (size_t at = 0; at < snapshot->resource_count; at++) {
        if (offline_classic_script(&snapshot->views[at]))
            snapshot->classic_scripts++;
        if (offline_compile_candidate(&snapshot->views[at],
                                      compile_missing_bytecode)
            && bytecode.total < OFFLINE_APP_BYTECODE_SCRIPT_LIMIT)
            bytecode.total++;
    }
    bool okay = offline_pack_begin(&sink,
                                   (uint32_t) snapshot->resource_count);
    for (size_t at = 0; okay && at < snapshot->resource_count; at++) {
        if (!tilefinch_platform_cooperate("offline-app-pack", at)) {
            snapshot->cancelled = true;
            okay = false;
            break;
        }
        BrowserOfflineCacheView packed = snapshot->views[at];
        unsigned char *compiled = NULL;
        if (!offline_pack_bytecode_fits(
                &bytecode, packed.classic_script_bytecode == NULL
                               ? 0 : packed.classic_script_bytecode_length)) {
            packed.classic_script_bytecode = NULL;
            packed.classic_script_bytecode_length = 0;
        }
        if (packed.classic_script_bytecode_length == 0
            && offline_pack_bytecode_admit(&bytecode, &packed,
                                           compile_missing_bytecode)) {
            uint64_t source_hash = browser_session_script_source_hash(
                BROWSER_SESSION_SOURCE_HASH_SEED, packed.data, packed.length);
            OfflineStagedScript *staged =
                offline_staged_find(library, &packed, source_hash);
            if (staged != NULL
                && offline_pack_bytecode_fits(&bytecode, staged->length)) {
                packed.classic_script_bytecode = staged->bytecode;
                packed.classic_script_bytecode_length = staged->length;
            } else if (!offline_pack_bytecode_compile(
                           library, &bytecode, &packed, &compiled)) {
                snapshot->cancelled = true;
                okay = false;
                break;
            }
            /* A preview keeps what it compiled for the install. */
            OfflineAppStagedBytecode *keep = library->staged;
            if (compiled != NULL && file == NULL && keep != NULL
                && keep->count < OFFLINE_APP_BYTECODE_SCRIPT_LIMIT) {
                OfflineStagedScript *slot = &keep->scripts[keep->count];
                slot->url = budget_malloc_category(
                    library->budget, BUDGET_CATEGORY_SESSION,
                    strlen(packed.url) + 1u);
                if (slot->url != NULL) {
                    memcpy(slot->url, packed.url, strlen(packed.url) + 1u);
                    slot->source_hash = source_hash;
                    slot->source_length = packed.length;
                    slot->bytecode = compiled;
                    slot->length = packed.classic_script_bytecode_length;
                    keep->count++;
                    compiled = NULL;
                }
            }
        }
        bytecode.bytecode_bytes += packed.classic_script_bytecode_length;
        if (packed.classic_script_bytecode_length != 0)
            snapshot->bytecode_scripts++;
        okay = offline_pack_view(&sink, &packed);
        budget_free(library->budget, compiled);
    }
    snapshot->pack_length = okay ? sink.length : 0;
    snapshot->pack_hash = okay ? sink.hash : 0;
    return okay;
}

bool offline_library_preview_web_app(
    OfflineLibrary *library, PocDocument *document, BrowserSession *session,
    const char *source_url, const TilefinchWebAppManifest *manifest,
    const unsigned char *icon, size_t icon_length,
    OfflineWebAppPreview *preview, char *error, size_t error_size)
{
    if (preview != NULL) *preview = (OfflineWebAppPreview) {0};
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (library == NULL || document == NULL || session == NULL
        || source_url == NULL || manifest == NULL || preview == NULL
        || strlen(source_url) >= OFFLINE_LIBRARY_URL_LIMIT
        || icon_length > OFFLINE_LIBRARY_APP_ICON_LIMIT
        || !offline_library_load(library)) {
        offline_error(error, error_size, "offline app input is invalid");
        return false;
    }
    OfflineAppSnapshot snapshot;
    if (!offline_app_snapshot_collect(
            library, document, session, source_url, &snapshot,
            error, error_size)) return false;
    /* Without room to keep the artifacts the install simply compiles. */
    offline_library_discard_staged(library);
    library->staged = budget_calloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, 1,
        sizeof(*library->staged));
    if (!offline_app_snapshot_stream(library, &snapshot, true, NULL)) {
        offline_error(error, error_size, snapshot.cancelled
                      ? "offline app preview stopped"
                      : "offline app exceeded snapshot bounds");
        offline_library_discard_staged(library);
        offline_app_snapshot_destroy(library, &snapshot);
        return false;
    }
    preview->estimated_bytes = (uint64_t) snapshot.html.length
        + snapshot.pack_length + icon_length;
    preview->document_hash = offline_hash(
        snapshot.html.data, snapshot.html.length);
    preview->resource_hash = snapshot.pack_hash;
    preview->icon_hash = icon_length == 0 ? 0 : offline_hash(icon, icon_length);
    preview->resource_count = (uint32_t) snapshot.resource_count;
    preview->operation = OFFLINE_WEB_APP_INSTALL;
    for (size_t at = 0; at < library->count; at++) {
        const OfflineLibraryItem *item = &library->items[at];
        if (item->type != OFFLINE_ITEM_WEB_APP
            || strcmp(item->source_url, source_url) != 0) continue;
        bool unchanged = item->article_hash == preview->document_hash
            && item->auxiliary_hash == preview->resource_hash
            && item->icon_hash == preview->icon_hash
            && item->app_theme_color == manifest->theme_color
            && item->app_theme_alpha == manifest->theme_alpha
            && item->app_display_mode == (uint8_t) manifest->display_mode
            && item->app_theme_color_valid == manifest->theme_color_valid;
        preview->operation = unchanged
            ? OFFLINE_WEB_APP_REINSTALL : OFFLINE_WEB_APP_UPDATE;
        break;
    }
    offline_app_snapshot_destroy(library, &snapshot);
    return true;
}

static bool offline_write_app_pack(OfflineLibrary *library, uint32_t id,
                                   OfflineAppSnapshot *snapshot)
{
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(library, id, ".app-pack.tmp", path,
                                   sizeof(path))) return false;
    FILE *file = store_open(path, "wb");
    bool okay = file != NULL
        && offline_app_snapshot_stream(library, snapshot, true, file)
        && fflush(file) == 0 && ferror(file) == 0;
    if (file != NULL && fclose(file) != 0) okay = false;
    if (!okay) (void) store_remove(path);
    return okay;
}

/* Web apps keep the fingerprint of their stored bytecode in the item's
   media-duration field, which they do not otherwise use, so the index
   format (and an older build after an A/B rollback) is unchanged: bit 63
   marks it known, bits 40-47 count classic scripts, bits 32-39 those with
   bytecode, and bits 0-31 hold the compiler ABI that produced it. */
#define OFFLINE_APP_FINGERPRINT_KNOWN (UINT64_C(1) << 63)
#define OFFLINE_APP_BYTECODE_SCRIPTS(fingerprint) \
    ((unsigned) (((fingerprint) >> 32) & 0xffu))
#define OFFLINE_APP_CLASSIC_SCRIPTS(fingerprint) \
    ((unsigned) (((fingerprint) >> 40) & 0xffu))

static uint64_t offline_app_fingerprint(size_t classic, size_t scripts,
                                        uint32_t abi)
{
    return OFFLINE_APP_FINGERPRINT_KNOWN | (uint64_t) (classic & 0xffu) << 40
        | (uint64_t) (scripts & 0xffu) << 32 | (scripts == 0 ? 0u : abi);
}

/* Publish a generation whose temporaries are written under item->id into
   `slot`, replacing `previous` when `replacing`. False leaves the index as
   it was; the caller removes the new generation's files. */
static bool offline_app_publish(OfflineLibrary *library, size_t slot,
                                bool replacing,
                                const OfflineLibraryItem *previous,
                                const OfflineLibraryItem *item,
                                char *error, size_t error_size)
{
    uint64_t free_bytes = 0;
    if (!tilefinch_platform_query_free_space(library->directory, &free_bytes)
        || free_bytes < OFFLINE_ARTICLE_FREE_SPACE_RESERVE) {
        offline_error(error, error_size,
                      "not enough free " OFFLINE_LIB_STORAGE_LOWER " space");
        return false;
    }
    char temporary[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char final[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    static const char *const pairs[][2] = {
        {".app-html.tmp", ".app.html"}, {".app-pack.tmp", ".app.pack"},
        {".app-icon.tmp", ".app.icon"}
    };
    for (size_t at = 0; at < (item->icon_bytes == 0 ? 2u : 3u); at++) {
        if (!offline_library_item_path(library, item->id, pairs[at][0],
                                       temporary, sizeof(temporary))
            || !offline_library_item_path(library, item->id, pairs[at][1],
                                          final, sizeof(final)))
            return false;
        if (!tilefinch_platform_replace_file(temporary, final, NULL))
            return false;
    }
    /* A supervised Library screen may be drawing this row: write it under
       the fence, never across the index save. */
    size_t count = library->count;
    offline_index_put(library, slot, item, replacing ? count : count + 1u);
    if (!offline_library_save(library)) {
        offline_index_put(library, slot, replacing ? previous : NULL, count);
        offline_error(error, error_size, "offline index could not be saved");
        return false;
    }
    if (replacing) offline_remove_app_payloads(library, previous->id);
    return true;
}

bool offline_library_save_web_app(
    OfflineLibrary *library, PocDocument *document, BrowserSession *session,
    const char *source_url, const TilefinchWebAppManifest *manifest,
    const unsigned char *icon, size_t icon_length,
    uint32_t *saved_id, char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (library == NULL || document == NULL || session == NULL
        || source_url == NULL || manifest == NULL
        || strlen(source_url) >= OFFLINE_LIBRARY_URL_LIMIT
        || icon_length > OFFLINE_LIBRARY_APP_ICON_LIMIT
        || !offline_library_load(library) || !offline_directory_ready(library)) {
        offline_error(error, error_size, "offline app input is invalid");
        offline_library_discard_staged(library);
        return false;
    }
    OfflineAppSnapshot snapshot;
    if (!offline_app_snapshot_collect(
            library, document, session, source_url, &snapshot,
            error, error_size)) {
        offline_library_discard_staged(library);
        return false;
    }
    OfflineBlob *html = &snapshot.html;
    size_t slot = library->count;
    for (size_t at = 0; at < library->count; at++)
        if (library->items[at].type == OFFLINE_ITEM_WEB_APP
            && strcmp(library->items[at].source_url, source_url) == 0) {
            slot = at;
            break;
        }
    if (slot == library->count && library->count >= OFFLINE_LIBRARY_ITEM_LIMIT) {
        offline_error(error, error_size,
                      "offline app exceeded storage or write bounds");
        goto release;
    }
    /* Pre-flight against what is certainly written (markup, captured
       bodies, icon); compiler artifacts are only known once streamed, so
       the reserve is re-checked after every payload is on the stick. */
    uint64_t free_bytes = 0;
    if (!tilefinch_platform_query_free_space(library->directory, &free_bytes)
        || free_bytes < (uint64_t) html->length + snapshot.resource_bytes
               + icon_length + OFFLINE_ARTICLE_FREE_SPACE_RESERVE) {
        offline_error(error, error_size,
                      "not enough free " OFFLINE_LIB_STORAGE_LOWER " space");
        goto release;
    }
    bool replacing = slot < library->count;
    OfflineLibraryItem previous = {0};
    if (replacing) previous = library->items[slot];
    uint32_t previous_next_id = library->next_id;
    uint32_t id = offline_library_allocate_id(library);
    if (id == 0) {
        offline_error(error, error_size, "offline library has no free identifier");
        goto release;
    }
    OfflineBlob icon_blob = {
        .budget = library->budget, .data = (unsigned char *) icon,
        .length = icon_length, .capacity = icon_length,
        .limit = OFFLINE_LIBRARY_APP_ICON_LIMIT
    };
    if (!offline_write_app_pack(library, id, &snapshot)
        || !offline_write_blob(library, id, ".app-html.tmp", html)
        || (icon_length != 0
            && !offline_write_blob(library, id, ".app-icon.tmp", &icon_blob))) {
        offline_error(error, error_size, snapshot.cancelled
                      ? "offline app install stopped"
                      : "offline app exceeded storage or write bounds");
        goto fail;
    }
    OfflineLibraryItem item = {
        .id = id, .type = OFFLINE_ITEM_WEB_APP, .state = OFFLINE_ITEM_READY,
        .content_bytes = html->length, .audio_bytes = snapshot.pack_length,
        .downloaded_bytes = html->length + snapshot.pack_length + icon_length,
        .saved_at_unix = offline_now_unix(),
        .article_hash = offline_hash(html->data, html->length),
        .auxiliary_hash = snapshot.pack_hash,
        .icon_hash = icon_length == 0 ? 0 : offline_hash(icon, icon_length),
        .resource_count = (uint32_t) snapshot.resource_count,
        .icon_bytes = (uint32_t) icon_length,
        .app_theme_color = manifest->theme_color,
        .app_theme_alpha = manifest->theme_alpha,
        .app_display_mode = (uint8_t) manifest->display_mode,
        .app_theme_color_valid = manifest->theme_color_valid,
        .duration_ms = offline_app_fingerprint(
            snapshot.classic_scripts, snapshot.bytecode_scripts,
            TILEFINCH_QUICKJS_BYTECODE_ABI)
    };
    const char *name = manifest->short_name[0] != '\0'
        ? manifest->short_name : manifest->name;
    const char *fallback = document->title != NULL && document->title[0] != '\0'
        ? document->title : "Offline app";
    offline_copy_utf8(item.title, sizeof(item.title),
                      name[0] != '\0' ? name : fallback);
    snprintf(item.source_url, sizeof(item.source_url), "%s", source_url);
    if (!offline_app_publish(library, slot, replacing, &previous, &item,
                             error, error_size)) {
        library->next_id = previous_next_id;
        goto fail;
    }
    if (saved_id != NULL) *saved_id = id;
    offline_library_discard_staged(library);
    offline_app_snapshot_destroy(library, &snapshot);
    return true;
fail:
    offline_remove_app_payloads(library, id);
    if (library->next_id != previous_next_id
        && (slot >= library->count || library->items[slot].id != id))
        library->next_id = previous_next_id;
release:
    offline_library_discard_staged(library);
    offline_app_snapshot_destroy(library, &snapshot);
    return false;
}

static bool offline_read_file(const OfflineLibrary *library, Budget *budget,
                              uint32_t id, const char *suffix, size_t size,
                              uint32_t hash, unsigned char **output)
{
    if (size == 0 || size > SIZE_MAX - 1u || output == NULL) return false;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(library, id, suffix, path, sizeof(path)))
        return false;
    unsigned char *data = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, size + 1u);
    FILE *file = data == NULL ? NULL : store_open(path, "rb");
    bool okay = file != NULL && fread(data, 1, size, file) == size
        && fgetc(file) == EOF && !ferror(file);
    if (file != NULL && fclose(file) != 0) okay = false;
    if (okay) okay = offline_hash(data, size) == hash;
    if (!okay) {
        budget_free(budget, data);
        return false;
    }
    data[size] = 0;
    *output = data;
    return true;
}

/* Packs are restored record by record straight from the file. Reading the
   whole pack first and then copying each member into the session cache held
   the package twice at launch; now only one record's body and bytecode are
   transient beside the cache. The pack checksum is accumulated while
   streaming and checked at the end; a pack that fails it (or any other check
   after the first member was admitted) has the session cache cleared, so
   nothing from an unauthenticated package outlives the failed launch. */
typedef struct {
    FILE *file;
    uint32_t hash;
    size_t remaining;
} OfflinePackReader;

static bool offline_reader_bytes(OfflinePackReader *reader, void *output,
                                 size_t length)
{
    if (length > reader->remaining
        || (length != 0 && fread(output, 1, length, reader->file) != length))
        return false;
    reader->hash = offline_hash_update(reader->hash, output, length);
    reader->remaining -= length;
    return true;
}

static bool offline_reader_u32(OfflinePackReader *reader, uint32_t *value)
{
    unsigned char bytes[4];
    size_t used = 0;
    return offline_reader_bytes(reader, bytes, sizeof(bytes))
        && get_u32(bytes, sizeof(bytes), &used, value);
}

static bool offline_reader_text(OfflinePackReader *reader, char *output,
                                size_t capacity)
{
    uint32_t length = 0;
    if (!offline_reader_u32(reader, &length) || length >= capacity
        || !offline_reader_bytes(reader, output, length)) return false;
    output[length] = '\0';
    return true;
}

/* One TFAPP01 record's metadata; its body and bytecode follow. */
typedef struct {
    uint32_t kind, body_length, bytecode_length, bytecode_abi;
    uint32_t fields[14];
    char url[OFFLINE_LIBRARY_URL_LIMIT];
    char content_type[128];
    char response_url[OFFLINE_LIBRARY_URL_LIMIT];
    char referrer_policy[BROWSER_REFERRER_POLICY_LIMIT];
} OfflinePackRecord;

static bool offline_pack_open(const OfflineLibrary *library,
                              const OfflineLibraryItem *item, char *path,
                              size_t path_size, OfflinePackReader *reader,
                              uint32_t *version, uint32_t *count)
{
    unsigned char header[sizeof(offline_app_pack_magic)];
    *reader = (OfflinePackReader) {
        .hash = OFFLINE_HASH_SEED, .remaining = (size_t) item->audio_bytes
    };
    return item->audio_bytes <= OFFLINE_LIBRARY_APP_PACK_LIMIT
        && offline_library_item_path(library, item->id, ".app.pack", path,
                                     path_size)
        && (reader->file = store_open(path, "rb")) != NULL
        && offline_reader_bytes(reader, header, sizeof(header))
        && memcmp(header, offline_app_pack_magic, sizeof(header)) == 0
        && offline_reader_u32(reader, version)
        && offline_reader_u32(reader, count)
        && (*version == 1u || *version == 2u)
        && *count == item->resource_count
        && *count <= BROWSER_OFFLINE_CACHE_ENTRY_LIMIT;
}

static bool offline_pack_record(OfflinePackReader *reader, uint32_t version,
                                OfflinePackRecord *record)
{
    record->bytecode_length = record->bytecode_abi = 0;
    if (!offline_reader_u32(reader, &record->kind)
        || !offline_reader_u32(reader, &record->body_length)
        || (version >= 2u
            && (!offline_reader_u32(reader, &record->bytecode_length)
                || !offline_reader_u32(reader, &record->bytecode_abi)))
        || !offline_reader_text(reader, record->url, sizeof(record->url))
        || !offline_reader_text(reader, record->content_type,
                                sizeof(record->content_type))
        || !offline_reader_text(reader, record->response_url,
                                sizeof(record->response_url))
        || !offline_reader_text(reader, record->referrer_policy,
                                sizeof(record->referrer_policy)))
        return false;
    for (size_t field = 0; field < 14u; field++)
        if (!offline_reader_u32(reader, &record->fields[field])) return false;
    return record->body_length != 0
        && record->body_length <= reader->remaining
        && record->bytecode_length <= OFFLINE_LIBRARY_APP_BYTECODE_LIMIT
        && record->bytecode_length
               <= reader->remaining - record->body_length
        && record->kind <= BROWSER_OFFLINE_CACHE_MODULE;
}

static BrowserOfflineCacheView offline_pack_record_view(
    const OfflinePackRecord *record, const unsigned char *body)
{
    const uint32_t *fields = record->fields;
    return (BrowserOfflineCacheView) {
        .kind = (BrowserOfflineCacheKind) record->kind,
        .url = record->url, .content_type = record->content_type,
        .response_url = record->response_url,
        .response_referrer_policy = record->referrer_policy,
        .data = body, .length = record->body_length,
        .resource_grant = {
            .destination = (TilefinchRequestDestination) fields[0],
            .mode = (TilefinchRequestMode) fields[1],
            .credentials = (TilefinchCredentialsMode) fields[2],
            .corp = (TilefinchCrossOriginResourcePolicy) fields[3],
            .initiator_opaque = fields[4] != 0,
            .final_same_origin = fields[5] != 0,
            .final_same_site = fields[6] != 0,
            .cors_validated = fields[7] != 0,
            .nosniff = fields[8] != 0,
            .mime_validated = fields[9] != 0
        },
        .module_credentials = (TilefinchCredentialsMode) fields[10],
        .module_cors_validated = fields[11] != 0,
        .module_redirect_origin_tainted = fields[12] != 0,
        .module_javascript_mime_validated = fields[13] != 0
    };
}

static bool offline_pack_finished(OfflinePackReader *reader,
                                  const OfflineLibraryItem *item)
{
    bool okay = reader->remaining == 0 && fgetc(reader->file) == EOF
        && !ferror(reader->file) && reader->hash == item->auxiliary_hash;
    if (fclose(reader->file) != 0) okay = false;
    reader->file = NULL;
    return okay;
}

/* Loading CSS can attach a compact parsed/compiled artifact to a restored
   response before a deferred game script requests its own body. Without
   bounded headroom, a package that exactly fills the user's ordinary cache
   limit can evict that script and incorrectly fall through to the network.
   This allowance is cache capacity, not an eager allocation. */
#define OFFLINE_LIBRARY_APP_RUNTIME_CACHE_HEADROOM (128u * 1024u)
#define OFFLINE_RESTORE_SCRATCH (16u * 1024u)

bool offline_library_read_web_app(
    const OfflineLibrary *library, Budget *budget, BrowserSession *session,
    uint32_t id, char **html, size_t *length,
    char *error, size_t error_size)
{
    if (html != NULL) *html = NULL;
    if (length != NULL) *length = 0;
    const OfflineLibraryItem *item = offline_library_find(library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_WEB_APP
        || item->state != OFFLINE_ITEM_READY || budget == NULL
        || session == NULL || html == NULL || length == NULL
        || item->content_bytes > OFFLINE_LIBRARY_APP_DOCUMENT_LIMIT
        || item->audio_bytes > OFFLINE_LIBRARY_APP_PACK_LIMIT) {
        offline_error(error, error_size, "offline app is unavailable");
        return false;
    }
    unsigned char *document = NULL, *record = NULL, *scratch = NULL;
    OfflinePackReader reader = {0};
    bool admitted = false;
    size_t deferred = 0;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    uint32_t version = 0, count = 0;
    size_t pack_bytes = (size_t) item->audio_bytes;
    size_t working_set_bytes =
        pack_bytes + OFFLINE_LIBRARY_APP_RUNTIME_CACHE_HEADROOM;
    OfflinePackRecord *meta = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, sizeof(*meta));
    if (meta == NULL
        || !offline_read_file(library, budget, id, ".app.html",
                              (size_t) item->content_bytes,
                              item->article_hash, &document)
        || !offline_pack_open(library, item, path, sizeof(path), &reader,
                              &version, &count)
        /* The transient-cache preference is not an installability contract.
           A valid bounded app may be larger when it carries source-bound
           bytecode, so admit this package's complete working set without
           allocating it eagerly. Leave bounded room for CSS/image compiler
           artifacts created while the app starts. */
        || !browser_session_cache_ensure_maximum_bytes(
               session, working_set_bytes)
        /* Reserve the complete installed working set before inserting its
           first member. Otherwise unrelated older cache data can make the
           app evict its large main script while later resources from this
           same package are still being restored. */
        || !browser_session_cache_reserve_working_set(
               session, working_set_bytes)) goto fail;
    /* Classic scripts with current bytecode are restored as bytecode only:
       their source is hashed through a small scratch buffer for the pack
       checksum and stays on the Memory Stick until something needs it.
       Without the scratch or the session's deferred set, every record is
       restored with its source as before. */
    if (version >= 2u && budget == session->budget
        && browser_session_offline_deferred_begin(
               session, item->source_url, path))
        scratch = budget_malloc_category(
            budget, BUDGET_CATEGORY_SESSION, OFFLINE_RESTORE_SCRATCH);
    for (uint32_t at = 0; at < count; at++) {
        if (!offline_pack_record(&reader, version, meta)) goto fail;
        bool current = meta->bytecode_length != 0
            && meta->bytecode_abi == TILEFINCH_QUICKJS_BYTECODE_ABI;
        if (scratch != NULL && current
            && meta->kind == BROWSER_OFFLINE_CACHE_RESOURCE
            && meta->fields[0] == TILEFINCH_DESTINATION_SCRIPT
            && script_module_mime_type_allowed(meta->content_type)) {
            uint64_t offset = (uint64_t) (pack_bytes - reader.remaining);
            uint64_t source_hash = BROWSER_SESSION_SOURCE_HASH_SEED;
            for (size_t left = meta->body_length; left != 0;) {
                size_t chunk = left < OFFLINE_RESTORE_SCRATCH
                    ? left : OFFLINE_RESTORE_SCRATCH;
                if (!offline_reader_bytes(&reader, scratch, chunk)) goto fail;
                source_hash = browser_session_script_source_hash(
                    source_hash, scratch, chunk);
                left -= chunk;
            }
            record = budget_malloc_category(
                budget, BUDGET_CATEGORY_SESSION, meta->bytecode_length);
            BrowserSharedBody *bytecode = NULL;
            if (record == NULL
                || !offline_reader_bytes(&reader, record,
                                         meta->bytecode_length)
                || (bytecode = browser_shared_body_take(
                        budget, record, meta->bytecode_length)) == NULL)
                goto fail;
            record = NULL;
            BrowserOfflineCacheView view =
                offline_pack_record_view(meta, NULL);
            admitted = true;
            if (!browser_session_offline_deferred_add(
                    session, &view, source_hash, offset, bytecode)) {
                browser_shared_body_release(bytecode);
                goto fail;
            }
            deferred++;
            continue;
        }
        /* One exact allocation per member: its body and optional bytecode
           are consumed (copied into the cache) and released before the next
           member is read. */
        size_t record_length =
            (size_t) meta->body_length + meta->bytecode_length;
        record = budget_malloc_category(
            budget, BUDGET_CATEGORY_SESSION, record_length);
        if (record == NULL
            || !offline_reader_bytes(&reader, record, record_length))
            goto fail;
        BrowserOfflineCacheView view = offline_pack_record_view(meta, record);
        admitted = true;
        if (!browser_session_cache_restore_offline(
                session, item->source_url, &view)) goto fail;
        if (current) {
            /* A compiler artifact never grants resource authority. The
               response above was independently restored and byte-for-byte
               binds this optional accelerator to its source. */
            (void) browser_session_classic_script_bytecode_put(
                session, view.url, view.data, view.length,
                record + meta->body_length, meta->bytecode_length);
        }
        budget_free(budget, record);
        record = NULL;
    }
    if (!offline_pack_finished(&reader, item)) goto fail;
    budget_free(budget, scratch);
    budget_free(budget, meta);
    if (deferred == 0) browser_session_offline_deferred_clear(session);
    *html = (char *) document;
    *length = (size_t) item->content_bytes;
    return true;
fail:
    if (reader.file != NULL) (void) fclose(reader.file);
    budget_free(budget, record);
    budget_free(budget, scratch);
    budget_free(budget, meta);
    budget_free(budget, document);
    browser_session_offline_deferred_clear(session);
    if (admitted) browser_session_cache_clear(session);
    offline_error(error, error_size, "offline app failed integrity checks");
    return false;
}

/* An entry saved before fingerprints existed: read only its record headers
   (bodies are skipped) to learn what its bytecode was compiled for. */
static void offline_app_probe(OfflineLibrary *library,
                              OfflineLibraryItem *item)
{
    OfflinePackReader reader = {0};
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    uint32_t version = 0, count = 0, abi = 0;
    size_t scripts = 0, classic = 0;
    OfflinePackRecord *meta = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, sizeof(*meta));
    bool okay = meta != NULL
        && offline_pack_open(library, item, path, sizeof(path), &reader,
                             &version, &count);
    for (uint32_t at = 0; okay && at < count; at++) {
        okay = offline_pack_record(&reader, version, meta);
        size_t skip = okay ? (size_t) meta->body_length
            + meta->bytecode_length : 0;
        okay = okay && skip <= (size_t) LONG_MAX
            && fseek(reader.file, (long) skip, SEEK_CUR) == 0;
        if (okay) reader.remaining -= skip;
        BrowserOfflineCacheView view = offline_pack_record_view(meta, NULL);
        if (okay && offline_classic_script(&view)) classic++;
        if (okay && meta->bytecode_length != 0) {
            scripts++;
            /* One stale artifact is enough to make the app stale. */
            if (abi == 0 || meta->bytecode_abi
                               != TILEFINCH_QUICKJS_BYTECODE_ABI)
                abi = meta->bytecode_abi;
        }
    }
    if (reader.file != NULL) (void) fclose(reader.file);
    budget_free(library->budget, meta);
    /* Only a pack read to its end is fingerprinted; a refused allocation
       or unreadable pack is probed again next time (its launch reports a
       damaged one). */
    if (okay && reader.remaining == 0)
        item->duration_ms = offline_app_fingerprint(classic, scripts, abi);
}

static bool offline_app_stale(const OfflineLibraryItem *item)
{
    return item->type == OFFLINE_ITEM_WEB_APP
        && item->state == OFFLINE_ITEM_READY
        && (item->duration_ms & OFFLINE_APP_FINGERPRINT_KNOWN) != 0
        && OFFLINE_APP_BYTECODE_SCRIPTS(item->duration_ms) != 0
        && (uint32_t) item->duration_ms != TILEFINCH_QUICKJS_BYTECODE_ABI;
}

bool offline_library_app_needs_recompile(
    OfflineLibrary *library, uint32_t id, unsigned *scripts)
{
    OfflineLibraryItem *item = offline_library_find_mutable(library, id);
    if (scripts != NULL) *scripts = 0;
    if (item == NULL || item->type != OFFLINE_ITEM_WEB_APP
        || item->state != OFFLINE_ITEM_READY) return false;
    if ((item->duration_ms & OFFLINE_APP_FINGERPRINT_KNOWN) == 0)
        offline_app_probe(library, item);
    if (scripts != NULL)
        *scripts = OFFLINE_APP_BYTECODE_SCRIPTS(item->duration_ms);
    return offline_app_stale(item);
}

/* Copy one verified payload to the new generation's temporary file. */
static bool offline_copy_payload(OfflineLibrary *library, uint32_t from,
                                 uint32_t to, const char *suffix,
                                 const char *temporary_suffix,
                                 uint64_t size, uint32_t hash)
{
    char source[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char target[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    unsigned char *chunk = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, OFFLINE_RESTORE_SCRATCH);
    FILE *in = NULL, *out = NULL;
    bool okay = chunk != NULL
        && offline_library_item_path(library, from, suffix, source,
                                     sizeof(source))
        && offline_library_item_path(library, to, temporary_suffix, target,
                                     sizeof(target))
        && (in = store_open(source, "rb")) != NULL
        && (out = store_open(target, "wb")) != NULL;
    uint32_t copied = OFFLINE_HASH_SEED;
    for (uint64_t left = size; okay && left != 0;) {
        size_t step = left < OFFLINE_RESTORE_SCRATCH
            ? (size_t) left : OFFLINE_RESTORE_SCRATCH;
        okay = fread(chunk, 1, step, in) == step
            && fwrite(chunk, 1, step, out) == step;
        copied = offline_hash_update(copied, chunk, step);
        left -= step;
    }
    okay = okay && fgetc(in) == EOF && copied == hash
        && fflush(out) == 0 && ferror(out) == 0;
    if (in != NULL) (void) fclose(in);
    if (out != NULL && fclose(out) != 0) okay = false;
    budget_free(library->budget, chunk);
    return okay;
}

bool offline_library_recompile_web_app(
    OfflineLibrary *library, uint32_t id, uint32_t *new_id,
    char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    size_t slot = 0;
    while (library != NULL && library->loaded && slot < library->count
           && library->items[slot].id != id) slot++;
    if (library == NULL || !library->loaded || slot == library->count
        || library->items[slot].type != OFFLINE_ITEM_WEB_APP
        || library->items[slot].state != OFFLINE_ITEM_READY
        || !offline_directory_ready(library)) {
        offline_error(error, error_size, "offline app is unavailable");
        return false;
    }
    /* Learn the script count (for progress) of an entry from an older
       build before copying it. */
    (void) offline_library_app_needs_recompile(library, id, NULL);
    const OfflineLibraryItem previous = library->items[slot];
    uint64_t free_bytes = 0;
    if (!tilefinch_platform_query_free_space(library->directory, &free_bytes)
        || free_bytes < previous.content_bytes + previous.audio_bytes
               + previous.icon_bytes + OFFLINE_ARTICLE_FREE_SPACE_RESERVE) {
        offline_error(error, error_size,
                      "not enough free " OFFLINE_LIB_STORAGE_LOWER " space");
        return false;
    }
    uint32_t previous_next_id = library->next_id;
    uint32_t fresh = offline_library_allocate_id(library);
    if (fresh == 0) {
        offline_error(error, error_size, "offline library has no free identifier");
        return false;
    }
    OfflinePackReader reader = {0};
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    uint32_t version = 0, count = 0;
    OfflinePackRecord *meta = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, sizeof(*meta));
    unsigned char *record = NULL, *compiled = NULL;
    OfflinePackSink sink = {
        .hash = OFFLINE_HASH_SEED, .limit = OFFLINE_LIBRARY_APP_PACK_LIMIT
    };
    bool cancelled = false;
    bool okay = meta != NULL
        && offline_copy_payload(library, id, fresh, ".app.html",
                                ".app-html.tmp", previous.content_bytes,
                                previous.article_hash)
        && (previous.icon_bytes == 0
            || offline_copy_payload(library, id, fresh, ".app.icon",
                                    ".app-icon.tmp", previous.icon_bytes,
                                    previous.icon_hash))
        && offline_pack_open(library, &previous, path, sizeof(path), &reader,
                             &version, &count)
        && offline_library_item_path(library, fresh, ".app-pack.tmp", path,
                                     sizeof(path))
        && (sink.file = store_open(path, "wb")) != NULL
        && offline_pack_begin(&sink, count);
    /* The same bounds as installation (OfflinePackBytecode). */
    OfflinePackBytecode bytecode = {
        .total = OFFLINE_APP_CLASSIC_SCRIPTS(previous.duration_ms)
    };
    if (bytecode.total > OFFLINE_APP_BYTECODE_SCRIPT_LIMIT)
        bytecode.total = OFFLINE_APP_BYTECODE_SCRIPT_LIMIT;
    size_t bytecode_scripts = 0, classic_scripts = 0;
    for (uint32_t at = 0; okay && at < count; at++) {
        okay = offline_pack_record(&reader, version, meta);
        size_t length = okay
            ? (size_t) meta->body_length + meta->bytecode_length : 0;
        okay = okay && (record = budget_malloc_category(
                            library->budget, BUDGET_CATEGORY_SESSION,
                            length)) != NULL
            && offline_reader_bytes(&reader, record, length);
        if (!okay) break;
        BrowserOfflineCacheView view =
            offline_pack_record_view(meta, record);
        bool current = meta->bytecode_abi == TILEFINCH_QUICKJS_BYTECODE_ABI
            && offline_pack_bytecode_fits(&bytecode, meta->bytecode_length);
        if (offline_classic_script(&view)) classic_scripts++;
        if (current) {
            view.classic_script_bytecode = record + meta->body_length;
            view.classic_script_bytecode_length = meta->bytecode_length;
        } else if (offline_pack_bytecode_admit(&bytecode, &view, true)
                   && !offline_pack_bytecode_compile(library, &bytecode,
                                                     &view, &compiled)) {
            cancelled = true;
            okay = false;
            break;
        }
        bytecode.bytecode_bytes += view.classic_script_bytecode_length;
        if (view.classic_script_bytecode_length != 0) bytecode_scripts++;
        okay = offline_pack_view(&sink, &view);
        budget_free(library->budget, compiled);
        budget_free(library->budget, record);
        compiled = record = NULL;
    }
    /* The old pack must authenticate completely before anything replaces
       it: a damaged pack is reported, never laundered into a new one. */
    okay = okay && offline_pack_finished(&reader, &previous);
    if (sink.file != NULL) {
        if (fflush(sink.file) != 0 || ferror(sink.file) != 0) okay = false;
        if (fclose(sink.file) != 0) okay = false;
    }
    if (reader.file != NULL) (void) fclose(reader.file);
    budget_free(library->budget, record);
    budget_free(library->budget, meta);
    OfflineLibraryItem item = previous;
    item.id = fresh;
    item.audio_bytes = sink.length;
    item.auxiliary_hash = sink.hash;
    item.downloaded_bytes =
        item.content_bytes + item.audio_bytes + item.icon_bytes;
    item.duration_ms = offline_app_fingerprint(
        classic_scripts, bytecode_scripts, TILEFINCH_QUICKJS_BYTECODE_ABI);
    if (!okay || !offline_app_publish(library, slot, true, &previous, &item,
                                      error, error_size)) {
        offline_remove_app_payloads(library, fresh);
        library->next_id = previous_next_id;
        if (error != NULL && error[0] == '\0')
            offline_error(error, error_size, cancelled
                          ? "offline app recompile stopped"
                          : "offline app could not be recompiled");
        return false;
    }
    if (new_id != NULL) *new_id = fresh;
    return true;
}

bool offline_library_read_web_app_icon(
    const OfflineLibrary *library, uint32_t id,
    unsigned char output[OFFLINE_LIBRARY_APP_ICON_LIMIT])
{
    const OfflineLibraryItem *item = offline_library_find(library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_WEB_APP
        || item->icon_bytes != OFFLINE_LIBRARY_APP_ICON_LIMIT
        || output == NULL) return false;
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    if (!offline_library_item_path(
            library, id, ".app.icon", path, sizeof(path))) return false;
    FILE *file = store_open(path, "rb");
    bool okay = file != NULL
        && fread(output, 1, OFFLINE_LIBRARY_APP_ICON_LIMIT, file)
               == OFFLINE_LIBRARY_APP_ICON_LIMIT
        && fgetc(file) == EOF && !ferror(file);
    if (file != NULL && fclose(file) != 0) okay = false;
    return okay && offline_hash(output, OFFLINE_LIBRARY_APP_ICON_LIMIT)
                       == item->icon_hash;
}

#ifdef TILEFINCH_APP_PROVIDER
_Static_assert(sizeof(((OfflineLibraryItem *)0)->video_id) == YOUTUBE_VIDEO_ID_CAPACITY,
               "video identity must fit the existing index");
bool offline_library_enqueue_youtube(
    OfflineLibrary *library, const char *watch_url, const char *title,
    uint32_t *queued_id, char *error, size_t error_size)
{
    if (library == NULL || !youtube_watch_url_supported(watch_url)
        || strlen(watch_url) >= OFFLINE_LIBRARY_URL_LIMIT
        || !offline_library_load(library)) {
        offline_error(error, error_size, "YouTube save route is invalid");
        return false;
    }
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
    if (!youtube_watch_url_video_id(watch_url, video_id)) return false;
    for (size_t index = 0; index < library->count; index++) {
        if (library->items[index].type == OFFLINE_ITEM_YOUTUBE
            && strcmp(library->items[index].video_id, video_id) == 0) {
            if (queued_id != NULL) *queued_id = library->items[index].id;
            return true;
        }
    }
    if (library->count >= OFFLINE_LIBRARY_ITEM_LIMIT) {
        offline_error(
            error, error_size,
            "offline library is full; delete its oldest saved item");
        return false;
    }
    uint32_t previous_next_id = library->next_id;
    uint32_t id = offline_library_allocate_id(library);
    if (id == 0) {
        offline_error(error, error_size, "offline library has no free identifier");
        return false;
    }
    OfflineLibraryItem *item = &library->items[library->count++];
    *item = (OfflineLibraryItem) {
        .id = id,
        .type = OFFLINE_ITEM_YOUTUBE,
        .state = OFFLINE_ITEM_QUEUED,
        .saved_at_unix = offline_now_unix()
    };
    offline_copy_utf8(item->title, sizeof(item->title),
                      title == NULL || title[0] == '\0'
                          ? "YouTube video" : title);
    snprintf(item->source_url, sizeof(item->source_url), "%s", watch_url);
    snprintf(item->video_id, sizeof(item->video_id), "%s", video_id);
    if (!offline_library_save(library)) {
        memset(item, 0, sizeof(*item));
        library->count--;
        library->next_id = previous_next_id;
        offline_error(error, error_size, "download queue could not be saved");
        return false;
    }
    if (queued_id != NULL) *queued_id = item->id;
    return true;
}

bool offline_library_apply_youtube_stream(
    OfflineLibrary *library, uint32_t id, const YoutubeStream *stream)
{
    OfflineLibraryItem *item = offline_library_find_mutable(library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE || stream == NULL
        || stream->content_length == 0
        || (stream->split_streams && stream->audio_content_length == 0))
        return false;
    OfflineLibraryItem previous = *item;
    /* The Downloads row shows this title. */
    bool held = offline_library_fence_acquire(library);
    item->content_bytes = stream->content_length;
    item->audio_bytes = stream->audio_content_length;
    item->duration_ms = stream->duration_ms;
    item->width = stream->width;
    item->height = stream->height;
    item->itag = stream->itag;
    item->audio_itag = stream->audio_itag;
    item->split_streams = stream->split_streams;
    if (stream->title[0] != '\0')
        offline_copy_utf8(item->title, sizeof(item->title), stream->title);
    offline_library_fence_release(library, held);
    if (offline_library_save(library)) return true;
    held = offline_library_fence_acquire(library);
    *item = previous;
    offline_library_fence_release(library, held);
    return false;
}

#endif

bool offline_library_remove(OfflineLibrary *library, uint32_t id)
{
    if (library == NULL || !library->loaded) return false;
    size_t index = 0;
    while (index < library->count && library->items[index].id != id) index++;
    if (index == library->count) return false;
    OfflineLibrary *previous = budget_malloc_category(
        library->budget, BUDGET_CATEGORY_SESSION, sizeof(*previous));
    if (previous == NULL) return false;
    *previous = *library;
    char downloaded_file[FILE_DOWNLOAD_PATH_LIMIT];
    /* A refused destination may belong to somebody else. Only a completed
       publication owns the final filename; partials have fixed owned paths. */
    bool have_file = library->items[index].state == OFFLINE_ITEM_READY
        && file_download_path(library, id, downloaded_file, sizeof(downloaded_file));
    char tombstone[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    char stored[FILE_DOWNLOAD_FILENAME_LIMIT];
    /* Best effort: on a full card the removal must still go ahead. */
    bool noted = have_file
        && offline_library_item_path(library, id, ".file.gone", tombstone,
                                     sizeof(tombstone))
        && file_download_stored_name(library->items[index].title, stored)
        && offline_write_file_tombstone(tombstone, stored);
    bool held = offline_library_fence_acquire(library);
    if (index + 1u < library->count)
        memmove(&library->items[index], &library->items[index + 1u],
                (library->count - index - 1u) * sizeof(library->items[0]));
    memset(&library->items[library->count - 1u], 0,
           sizeof(library->items[0]));
    library->count--;
    offline_library_fence_release(library, held);
    if (!offline_library_save(library)) {
        held = offline_library_fence_acquire(library);
        *library = *previous;
        offline_library_fence_release(library, held);
        budget_free(library->budget, previous);
        if (noted) (void) store_remove(tombstone);
        return false;
    }
    budget_free(library->budget, previous);
    struct stat published;
    bool file_left = have_file && store_remove(downloaded_file) != 0
        && store_stat(downloaded_file, &published) == 0;
    if (noted && !file_left) (void) store_remove(tombstone);
    const char *suffixes[] = {
        ".article.html", ".article.bak", ".article.tmp",
        ".app.html", ".app.pack", ".app.icon",
        ".app-html.tmp", ".app-pack.tmp", ".app-icon.tmp",
        ".video.mp4", ".audio.mp4", ".video.identity",
        ".video.part", ".audio.part", ".file.part", ".file.meta", ".file.meta.tmp", ".file.meta.old"
    };
    char path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 40u];
    for (size_t at = 0; at < sizeof(suffixes) / sizeof(suffixes[0]); at++)
        if (offline_library_item_path(
                library, id, suffixes[at], path, sizeof(path)))
            (void) store_remove(path);
    return true;
}

#ifdef TILEFINCH_APP_PROVIDER
/* Native PSP library pages include the localized app and ZIP actions.
   The standalone SDK exposes structured rows instead. */
typedef struct {
    Budget *budget;
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} OfflineHtml;

static bool html_append(OfflineHtml *html, const char *format, ...)
{
    if (html == NULL || html->failed) return false;
    va_list arguments;
    va_start(arguments, format);
    int wanted = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (wanted < 0 || (size_t) wanted > 65536u) {
        html->failed = true;
        return false;
    }
    size_t need = (size_t) wanted;
    if (html->length > 64u * 1024u || need > 64u * 1024u - html->length) {
        html->failed = true;
        return false;
    }
    if (html->length + need + 1u > html->capacity) {
        size_t capacity = html->capacity == 0 ? 4096u : html->capacity;
        while (capacity < html->length + need + 1u) capacity *= 2u;
        char *grown = budget_realloc_category(
            html->budget, BUDGET_CATEGORY_SESSION, html->data, capacity);
        if (grown == NULL) {
            html->failed = true;
            return false;
        }
        html->data = grown;
        html->capacity = capacity;
    }
    va_start(arguments, format);
    vsnprintf(html->data + html->length, need + 1u, format, arguments);
    va_end(arguments);
    html->length += need;
    return true;
}

static bool html_escape(OfflineHtml *html, const char *text)
{
    if (text == NULL) return true;
    for (const unsigned char *at = (const unsigned char *) text;
         *at != 0; at++) {
        if (*at == '&') { if (!html_append(html, "&amp;")) return false; }
        else if (*at == '<') { if (!html_append(html, "&lt;")) return false; }
        else if (*at == '>') { if (!html_append(html, "&gt;")) return false; }
        else if (*at == '"') { if (!html_append(html, "&quot;")) return false; }
        else if (!html_append(html, "%c", *at)) return false;
    }
    return true;
}

static bool offline_saved_date(
    uint64_t timestamp, char output[11])
{
    if (timestamp == 0 || output == NULL) return false;
    time_t value = (time_t) timestamp;
    if (value < 0 || (uint64_t) value != timestamp) return false;
    struct tm *parts = gmtime(&value);
    if (parts == NULL) return false;
    /* Formatted by hand rather than with strftime("%Y-%m-%d"), which is
       this browser's only strftime and would link newlib's whole formatter
       and locale tables for one date. For every year the old call could
       represent in ten characters (1970-9999 here, since value >= 1) the
       output is identical; a longer year fails here as it did there. */
    char formatted[40];
    int written = snprintf(formatted, sizeof(formatted), "%04d-%02d-%02d",
                           parts->tm_year + 1900, parts->tm_mon + 1,
                           parts->tm_mday);
    if (written != 10) return false;
    memcpy(output, formatted, 11);
    return true;
}

static bool html_label(OfflineHtml *html, const char *key)
{
    return html_escape(html, tilefinch_ui_logical_text(key));
}

bool offline_library_build_homebrew_page(Budget *budget, const char *root,
    char **output, size_t *length)
{
    if (!budget || !root || !output || !length) return false;
    *output = NULL; *length = 0;
    char (*names)[ZIP_INSTALL_FOLDER_NAME_LIMIT] = budget_calloc_category(budget,
        BUDGET_CATEGORY_SESSION, ZIP_INSTALL_MANAGED_LIMIT, ZIP_INSTALL_FOLDER_NAME_LIMIT);
    char (*titles)[ZIP_INSTALL_TITLE_LIMIT] = names == NULL ? NULL
        : budget_calloc_category(budget, BUDGET_CATEGORY_SESSION,
              ZIP_INSTALL_MANAGED_LIMIT, ZIP_INSTALL_TITLE_LIMIT);
    size_t count = 0;
    if (!titles || !zip_install_list(root, names, titles, ZIP_INSTALL_MANAGED_LIMIT, &count)) {
        budget_free(budget, titles); budget_free(budget, names); return false;
    }
    OfflineHtml html = {.budget = budget};
    bool okay = html_append(&html, "<!doctype html><meta name=viewport content=\"width=device-width\"><title>")
        && html_label(&html, "Installed homebrew")
        && html_append(&html, "</title><style>body{font:16px sans-serif;padding:16px}"
            "a{display:block;padding:10px;margin:4px 0}</style><body dir=auto><h1>")
        && html_label(&html, "Installed homebrew") && html_append(&html, "</h1><p>")
        && html_label(&html, "Only apps installed by Tilefinch appear here.") && html_append(&html, " ")
        && html_label(&html, "The whole app folder will be deleted.") && html_append(&html, " ")
        && html_label(&html, "Saved data inside it will also be deleted.") && html_append(&html, " ")
        && html_label(&html, "Downloaded ZIPs are managed separately.") && html_append(&html, "</p>");
    if (!count) okay = okay && html_append(&html, "<p>")
        && html_label(&html, "No installed homebrew found.") && html_append(&html, "</p>");
    for (size_t i = 0; okay && i < count; i++) {
        char encoded[ZIP_INSTALL_FOLDER_HEX_LIMIT];
        zip_install_encode_folder_name(names[i], encoded);
        okay = html_append(&html, "<a href=\"https://tilefinch.local/offline/remove-homebrew?name=%s\">", encoded)
            && html_label(&html, "Remove") && html_append(&html, " <span dir=auto>")
            && html_escape(&html, titles[i]) && html_append(&html, "</span>...</a>");
    }
    okay = okay && html_append(&html, "<a href=\"https://tilefinch.local/offline\">")
        && html_label(&html, "Downloads") && html_append(&html, "</a>");
    budget_free(budget, titles);
    budget_free(budget, names);
    if (!okay) { budget_free(budget, html.data); return false; }
    *output = html.data; *length = html.length; return true;
}

bool offline_library_build_file_page(const OfflineLibrary *library,
    Budget *budget, uint32_t id, char **output, size_t *length)
{
    if (output != NULL) *output = NULL;
    if (length != NULL) *length = 0;
    if (library == NULL || budget == NULL || output == NULL || length == NULL)
        return false;
    const OfflineLibraryItem *item = offline_library_find(library, id);
    char path[FILE_DOWNLOAD_PATH_LIMIT];
    if (item == NULL || item->state != OFFLINE_ITEM_READY
        || !file_download_path(library, id, path, sizeof(path))) return false;
    OfflineHtml html = {.budget = budget};
    bool okay = html_append(&html, "<!doctype html><meta name=viewport content=\"width=device-width\">"
        "<title>") && html_label(&html, "File download")
        && html_append(&html, "</title><style>body{font-family:sans-serif;padding:16px;"
        "background:#f4f4f4;color:#202020}h1{font-size:22px}p{overflow-wrap:anywhere}"
        "a{display:inline-block;padding:10px;margin:6px 12px 6px 0}</style><body dir=auto><h1>")
        && html_label(&html, "File saved") && html_append(&html, "</h1><p dir=auto>")
        && html_escape(&html, item->title) && html_append(&html, "</p><p dir=auto>")
        && html_escape(&html, path) && html_append(&html, "</p><p>%llu ", (unsigned long long)item->content_bytes)
        && html_label(&html, "bytes") && html_append(&html, ". ")
        && html_label(&html, "Keep this file, or copy it elsewhere using USB storage.")
        && html_append(&html, "</p><a href=\"https://tilefinch.local/offline\">")
        && html_label(&html, "Downloads") && html_append(&html, "</a>");
    if (okay && zip_install_path_candidate(path))
        okay = html_append(&html, "<a href=\"https://tilefinch.local/offline/extract?id=%u\">", (unsigned)id)
            && html_label(&html, "Install homebrew?") && html_append(&html, "</a>");
    if (okay) okay = html_append(&html, "<a href=\"https://tilefinch.local/offline/homebrew\">")
        && html_label(&html, "Installed homebrew") && html_append(&html, "</a>");
    if (!okay) { budget_free(budget, html.data); return false; }
    *output = html.data; *length = html.length;
    return true;
}

bool offline_library_build_page(
    const OfflineLibrary *library, Budget *budget,
    char **output, size_t *length)
{
    if (output != NULL) *output = NULL;
    if (length != NULL) *length = 0;
    if (library == NULL || !library->loaded || budget == NULL
        || output == NULL || length == NULL) return false;
    OfflineHtml html = {.budget = budget};
    uint64_t free_bytes = 0;
    bool have_free_space = tilefinch_platform_query_free_space(
        library->directory, &free_bytes);
    bool okay = html_append(
        &html, "<!doctype html><meta name=viewport content=\"width=device-width\">"
        "<style>body{font:16px/1.4 sans-serif;margin:0;padding:14px;background:#f6f4ee;"
        "color:#202020}h1{font-size:22px}.item{background:white;border:1px solid #ccc;"
        "border-radius:8px;padding:10px;margin:9px 0}.meta{color:#666;font-size:13px}"
        "a{color:#0645ad;margin-right:14px}</style><body dir=auto><h1>")
        && html_label(&html, "Saved offline") && html_append(&html, "</h1><p>")
#ifdef TILEFINCH_LIBRARY
        && html_label(&html, "Articles, offline web apps, videos, and downloaded files are stored in local storage.")
#else
        && html_label(&html, "Articles, offline web apps, videos, and downloaded files are stored on the Memory Stick.")
#endif
        && html_append(&html, "</p><a href=\"https://tilefinch.local/offline/homebrew\">")
        && html_label(&html, "Installed homebrew") && html_append(&html, "</a>");
    if (okay && have_free_space)
        okay = html_append(&html, "<p class=meta>")
            && html_label(&html, "Free space:")
            && html_append(&html, " %llu.%llu MB</p>",
            (unsigned long long) (free_bytes / UINT64_C(1048576)),
            (unsigned long long)
                ((free_bytes % UINT64_C(1048576)) * 10u
                 / UINT64_C(1048576)));
    bool have_queued = false;
    for (size_t index = 0; index < library->count; index++)
        if ((library->items[index].type == OFFLINE_ITEM_YOUTUBE
             || library->items[index].type == OFFLINE_ITEM_FILE)
            && library->items[index].state == OFFLINE_ITEM_QUEUED)
            have_queued = true;
    if (okay && have_queued)
        okay = html_append(
            &html, "<p><a href=\"https://tilefinch.local/offline/start-queue\">")
            && html_label(&html, "Start queued downloads")
            && html_append(&html, "</a></p>");
    if (okay && library->count == 0)
        okay = html_append(&html, "<p>")
            && html_label(&html, "Nothing saved yet.")
            && html_append(&html, "</p>");
    size_t oldest = 0;
    for (size_t index = 1; index < library->count; index++) {
        uint64_t candidate = library->items[index].saved_at_unix;
        uint64_t retained = library->items[oldest].saved_at_unix;
        if ((candidate != 0 && retained == 0)
            || (candidate != 0 && candidate < retained)) oldest = index;
    }
    if (okay && library->count == OFFLINE_LIBRARY_ITEM_LIMIT)
        okay = html_append(&html, "<p class=meta>")
            && html_label(&html, "Library full. The oldest item is marked "
                                 "below as a deletion suggestion.")
            && html_append(&html, "</p>");
    for (size_t index = 0; okay && index < library->count; index++) {
        const OfflineLibraryItem *item = &library->items[index];
        const char *state = item->state == OFFLINE_ITEM_READY ? "ready"
            : item->state == OFFLINE_ITEM_DOWNLOADING ? "downloading"
            : item->state == OFFLINE_ITEM_PAUSED ? "paused"
            : item->state == OFFLINE_ITEM_FAILED ? "failed" : "queued";
        unsigned percent = 0;
        uint64_t total = item->content_bytes + item->audio_bytes;
        if (item->type == OFFLINE_ITEM_FILE && item->state != OFFLINE_ITEM_READY)
            total = item->downloaded_bytes;
        if (total != 0)
            percent = (unsigned) (item->downloaded_bytes * 100u / total);
        /* A title, often a file name, starts from its own side. */
        okay = html_append(&html, "<section class=item><div dir=auto><strong>")
            && html_escape(&html, item->title)
            && html_append(&html, "</strong></div><div class=meta>")
            && html_label(&html,
                item->type == OFFLINE_ITEM_ARTICLE ? "Reader article"
                    : item->type == OFFLINE_ITEM_FILE ? "Downloaded file"
                    : item->type == OFFLINE_ITEM_WEB_APP ? "Offline web app"
                                                        : "YouTube video")
            && html_append(&html, " &middot; ") && html_label(&html, state);
        if (okay && total != 0)
            okay = html_append(
                &html, " &middot; %llu.%llu MB",
                (unsigned long long) (total / UINT64_C(1048576)),
                (unsigned long long)
                    ((total % UINT64_C(1048576)) * 10u
                     / UINT64_C(1048576)))
                && (item->type == OFFLINE_ITEM_YOUTUBE
                    || (html_append(&html, " ") && html_label(&html, "saved")));
        if (okay && item->type == OFFLINE_ITEM_YOUTUBE && total != 0)
            okay = html_append(&html, " &middot; %u%%", percent);
        char saved_date[11];
        if (okay && offline_saved_date(item->saved_at_unix, saved_date))
            okay = html_append(&html, " &middot; ") && html_label(&html, "saved")
                && html_append(&html, " %s", saved_date);
        if (okay && library->count == OFFLINE_LIBRARY_ITEM_LIMIT
            && index == oldest)
            okay = html_append(&html, " &middot; ") && html_label(&html, "oldest");
        bool stale = offline_app_stale(item);
        if (okay && stale)
            okay = html_append(&html, " &middot; ")
                && html_label(&html, "needs recompile");
        if (okay) okay = html_append(&html, "</div>");
        if (okay && stale)
            okay = html_append(
                &html, "<a href=\"https://tilefinch.local/offline/recompile"
                       "?id=%u\">", (unsigned) item->id)
                && html_label(&html, "Recompile")
                && html_append(&html, "</a><a href=\"https://"
                       "tilefinch.local/offline/app?id=%u\">", (unsigned) item->id)
                && html_label(&html, "Open anyway") && html_append(&html, "</a>");
        else if (okay && item->state == OFFLINE_ITEM_READY)
            okay = html_append(
                &html, "<a href=\"https://tilefinch.local/offline/%s?id=%u\">",
                item->type == OFFLINE_ITEM_ARTICLE ? "article"
                    : item->type == OFFLINE_ITEM_WEB_APP ? "app"
                    : item->type == OFFLINE_ITEM_FILE ? "file" : "video",
                (unsigned) item->id)
                && html_label(&html,
                    item->type == OFFLINE_ITEM_FILE ? "Show file"
                        : item->type == OFFLINE_ITEM_YOUTUBE ? "Play" : "Open")
                && html_append(&html, "</a>");
        if (okay && (item->type == OFFLINE_ITEM_YOUTUBE || item->type == OFFLINE_ITEM_FILE)
            && item->state != OFFLINE_ITEM_READY)
            okay = html_append(
                &html, "<a href=\"https://tilefinch.local/offline/resume?id=%u\">",
                (unsigned) item->id)
                && html_label(&html, item->state == OFFLINE_ITEM_DOWNLOADING
                                         ? "Pause" : "Resume")
                && html_append(&html, "</a>");
        if (okay)
            okay = html_append(
                &html, "<a href=\"https://tilefinch.local/offline/delete?id=%u\">",
                (unsigned) item->id)
                && html_label(&html, "Delete")
                && html_append(&html, "</a></section>");
    }
    if (!okay || html.failed || html.data == NULL) {
        budget_free(budget, html.data);
        return false;
    }
    *output = html.data;
    *length = html.length;
    return true;
}
#endif
