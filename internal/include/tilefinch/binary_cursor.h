#ifndef TILEFINCH_BINARY_CURSOR_H
#define TILEFINCH_BINARY_CURSOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * Bounds-checked, alignment-safe sequential reader over untrusted binary input.
 *
 * Every read checks `count > tf_cursor_remaining(cursor)` (never `pos + count`
 * overflow) and decodes multi-byte integers byte-by-byte so Allegrex MIPS and
 * UBSan alignment checks never fault on unaligned wire/file buffers.
 */
typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} TfCursor;

static inline TfCursor tf_cursor_init(const uint8_t *data, size_t size)
{
    TfCursor cursor = {
        .data = data,
        .size = data != NULL ? size : 0u,
        .pos = 0u
    };
    return cursor;
}

static inline size_t tf_cursor_remaining(const TfCursor *cursor)
{
    if (cursor == NULL || cursor->pos > cursor->size) return 0u;
    return cursor->size - cursor->pos;
}

static inline bool tf_cursor_eof(const TfCursor *cursor)
{
    return tf_cursor_remaining(cursor) == 0u;
}

static inline bool tf_cursor_seek(TfCursor *cursor, size_t offset)
{
    if (cursor == NULL || offset > cursor->size) return false;
    cursor->pos = offset;
    return true;
}

static inline bool tf_cursor_skip(TfCursor *cursor, size_t count)
{
    if (cursor == NULL || count > tf_cursor_remaining(cursor)) return false;
    cursor->pos += count;
    return true;
}

static inline bool tf_cursor_read_slice(
    TfCursor *cursor, size_t count, const uint8_t **out_ptr)
{
    if (cursor == NULL || count > tf_cursor_remaining(cursor)) return false;
    if (out_ptr != NULL) *out_ptr = cursor->data + cursor->pos;
    cursor->pos += count;
    return true;
}

static inline bool tf_cursor_read_bytes(
    TfCursor *cursor, void *dst, size_t count)
{
    const uint8_t *slice = NULL;
    if (!tf_cursor_read_slice(cursor, count, &slice)) return false;
    if (count != 0u) {
        if (dst == NULL) return false;
        memcpy(dst, slice, count);
    }
    return true;
}

static inline bool tf_cursor_expect_bytes(
    TfCursor *cursor, const void *expected, size_t count)
{
    const uint8_t *slice = NULL;
    if (expected == NULL && count != 0u) return false;
    if (!tf_cursor_read_slice(cursor, count, &slice)) return false;
    return count == 0u || memcmp(slice, expected, count) == 0;
}

static inline bool tf_cursor_subcursor(
    TfCursor *cursor, size_t count, TfCursor *out_sub)
{
    const uint8_t *slice = NULL;
    if (out_sub == NULL || !tf_cursor_read_slice(cursor, count, &slice))
        return false;
    *out_sub = tf_cursor_init(slice, count);
    return true;
}

static inline bool tf_cursor_read_u8(TfCursor *cursor, uint8_t *out)
{
    const uint8_t *slice = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 1u, &slice)) return false;
    *out = slice[0];
    return true;
}

static inline bool tf_cursor_read_u16_le(TfCursor *cursor, uint16_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 2u, &p)) return false;
    *out = (uint16_t) ((uint16_t) p[0] | ((uint16_t) p[1] << 8));
    return true;
}

static inline bool tf_cursor_read_u16_be(TfCursor *cursor, uint16_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 2u, &p)) return false;
    *out = (uint16_t) (((uint16_t) p[0] << 8) | (uint16_t) p[1]);
    return true;
}

static inline bool tf_cursor_read_u32_le(TfCursor *cursor, uint32_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 4u, &p)) return false;
    *out = (uint32_t) p[0]
        | ((uint32_t) p[1] << 8)
        | ((uint32_t) p[2] << 16)
        | ((uint32_t) p[3] << 24);
    return true;
}

static inline bool tf_cursor_read_u32_be(TfCursor *cursor, uint32_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 4u, &p)) return false;
    *out = ((uint32_t) p[0] << 24)
        | ((uint32_t) p[1] << 16)
        | ((uint32_t) p[2] << 8)
        | (uint32_t) p[3];
    return true;
}

static inline bool tf_cursor_read_u64_le(TfCursor *cursor, uint64_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 8u, &p)) return false;
    uint64_t value = 0u;
    for (size_t i = 0u; i < 8u; i++)
        value |= (uint64_t) p[i] << (i * 8u);
    *out = value;
    return true;
}

static inline bool tf_cursor_read_u64_be(TfCursor *cursor, uint64_t *out)
{
    const uint8_t *p = NULL;
    if (out == NULL || !tf_cursor_read_slice(cursor, 8u, &p)) return false;
    uint64_t value = 0u;
    for (size_t i = 0u; i < 8u; i++)
        value = (value << 8u) | (uint64_t) p[i];
    *out = value;
    return true;
}

#endif
