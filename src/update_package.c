#include "tilefinch/update.h"
#include "tilefinch/binary_cursor.h"

#include <string.h>

static bool path_component_valid(const char *start, size_t length)
{
    if (length == 0 || (length == 1 && start[0] == '.')
        || (length == 2 && start[0] == '.' && start[1] == '.')) return false;
    for (size_t index = 0; index < length; index++) {
        unsigned value = (unsigned char) start[index];
        if (!((value >= 'a' && value <= 'z')
              || (value >= 'A' && value <= 'Z')
              || (value >= '0' && value <= '9')
              || value == '.' || value == '_' || value == '-')) return false;
    }
    return true;
}

static bool package_path_safe(const char *path)
{
    if (path == NULL || path[0] == '\0' || path[0] == '/'
        || strchr(path, '\\') != NULL || strchr(path, ':') != NULL)
        return false;
    const char *component = path;
    for (const char *at = path;; at++) {
        if (*at != '/' && *at != '\0') continue;
        if (!path_component_valid(component, (size_t) (at - component)))
            return false;
        if (*at == '\0') break;
        component = at + 1;
    }
    return true;
}

bool tilefinch_update_package_path_allowed(const char *path)
{
    static const char *const exact[] = {
        "EBOOT.PBP", "roots.pem", "boot-defaults.cfg",
        "tilefinch-wasm.prx", "tilefinch-voice.prx"
    };
    if (!package_path_safe(path)) return false;
    for (size_t index = 0; index < sizeof(exact) / sizeof(exact[0]); index++)
        if (strcmp(path, exact[index]) == 0) return true;
    return strncmp(path, "fonts/", 6) == 0;
}

bool tilefinch_update_voice_package_path_allowed(const char *path)
{
    if (!package_path_safe(path)) return false;
    return strcmp(path, "model-info.tfv") == 0
        || strncmp(path, "model/", 6) == 0
        || strncmp(path, "LICENSES/", 9) == 0;
}

static unsigned char path_ascii_lower(unsigned char character)
{
    return (character >= 'A' && character <= 'Z')
        ? (unsigned char) (character - 'A' + 'a') : character;
}

static bool path_equal_ci(const char *left, const char *right, size_t length)
{
    for (size_t index = 0; index < length; index++) {
        if (path_ascii_lower((unsigned char) left[index])
            != path_ascii_lower((unsigned char) right[index]))
            return false;
    }
    return true;
}

static bool paths_collide(const char *left, const char *right)
{
    size_t left_length = strlen(left), right_length = strlen(right);
    if (left_length == right_length && path_equal_ci(left, right, left_length))
        return true;
    return (left_length < right_length
            && path_equal_ci(left, right, left_length)
            && right[left_length] == '/')
        || (right_length < left_length
            && path_equal_ci(left, right, right_length)
            && left[right_length] == '/');
}

static TilefinchUpdateStatus parse_package_table(
    const uint8_t *bytes, size_t length, uint64_t package_size,
    TilefinchUpdatePackage *package, const uint8_t magic[8],
    bool (*path_allowed)(const char *))
{
    if (bytes == NULL || package == NULL)
        return TILEFINCH_UPDATE_INVALID_ARGUMENT;
    TfCursor cursor = tf_cursor_init(bytes, length);
    if (tf_cursor_remaining(&cursor) < 16u) return TILEFINCH_UPDATE_TRUNCATED;
    if (!tf_cursor_expect_bytes(&cursor, magic, 8u))
        return TILEFINCH_UPDATE_BAD_MAGIC;
    uint16_t schema = 0u, count = 0u;
    uint32_t table_length = 0u;
    if (!tf_cursor_read_u16_be(&cursor, &schema)
        || !tf_cursor_read_u16_be(&cursor, &count)
        || !tf_cursor_read_u32_be(&cursor, &table_length))
        return TILEFINCH_UPDATE_TRUNCATED;
    if (schema != 1) return TILEFINCH_UPDATE_UNSUPPORTED_SCHEMA;
    if (count == 0 || count > TILEFINCH_UPDATE_MAX_FILES
        || table_length > TILEFINCH_UPDATE_MAX_PACKAGE_TABLE_BYTES - 16u)
        return TILEFINCH_UPDATE_LIMIT;
    TfCursor table = {0};
    if (!tf_cursor_subcursor(&cursor, table_length, &table))
        return TILEFINCH_UPDATE_TRUNCATED;
    uint64_t payload_start = UINT64_C(16) + table_length;
    if (payload_start > package_size) return TILEFINCH_UPDATE_TRUNCATED;
    TilefinchUpdatePackage parsed = {
        .file_count = count,
        .table_length = table_length,
        .payload_start = payload_start
    };
    uint64_t expected_offset = payload_start;
    for (size_t index = 0; index < count; index++) {
        uint8_t path_length = 0u;
        if (!tf_cursor_read_u8(&table, &path_length))
            return TILEFINCH_UPDATE_TRUNCATED;
        if (path_length == 0 || path_length > TILEFINCH_UPDATE_MAX_PATH_BYTES
            || !tf_cursor_read_bytes(&table, parsed.entries[index].path,
                                     path_length))
            return TILEFINCH_UPDATE_BAD_PATH;
        parsed.entries[index].path[path_length] = '\0';
        if (!path_allowed(parsed.entries[index].path))
            return TILEFINCH_UPDATE_BAD_PATH;
        if (!tf_cursor_read_u64_be(&table, &parsed.entries[index].size)
            || !tf_cursor_read_bytes(&table, parsed.entries[index].sha256, 32u)
            || !tf_cursor_read_u64_be(&table,
                                      &parsed.entries[index].payload_offset))
            return TILEFINCH_UPDATE_TRUNCATED;
        if (parsed.entries[index].size == 0
            || parsed.entries[index].payload_offset != expected_offset
            || parsed.entries[index].size > package_size - expected_offset) {
            return TILEFINCH_UPDATE_PACKAGE_MISMATCH;
        }
        expected_offset += parsed.entries[index].size;
        for (size_t prior = 0; prior < index; prior++)
            if (paths_collide(parsed.entries[prior].path,
                              parsed.entries[index].path))
                return TILEFINCH_UPDATE_DUPLICATE_PATH;
    }
    if (!tf_cursor_eof(&table) || expected_offset != package_size)
        return TILEFINCH_UPDATE_PACKAGE_MISMATCH;
    *package = parsed;
    return TILEFINCH_UPDATE_OK;
}

TilefinchUpdateStatus tilefinch_update_parse_package_table(
    const uint8_t *bytes, size_t length, uint64_t package_size,
    TilefinchUpdatePackage *package)
{
    static const uint8_t magic[8] = {
        'T', 'F', 'U', 'P', 'v', '1', 0, 0
    };
    return parse_package_table(
        bytes, length, package_size, package, magic,
        tilefinch_update_package_path_allowed);
}

TilefinchUpdateStatus tilefinch_update_parse_voice_package_table(
    const uint8_t *bytes, size_t length, uint64_t package_size,
    TilefinchUpdatePackage *package)
{
    static const uint8_t magic[8] = {
        'T', 'F', 'V', 'P', 'v', '1', 0, 0
    };
    return parse_package_table(
        bytes, length, package_size, package, magic,
        tilefinch_update_voice_package_path_allowed);
}
