#ifndef TILEFINCH_STORE_BINARY_H
#define TILEFINCH_STORE_BINARY_H

#include <stddef.h>
#include <stdint.h>

/* The session and TLS stores share FNV-1a and little-endian integers. */
static inline uint32_t store_hash_update(uint32_t hash, const void *data,
                                         size_t length)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < length; i++) {
        hash = (hash ^ bytes[i]) * UINT32_C(16777619);
    }
    return hash;
}

static inline void store_put_u32(unsigned char output[4], uint32_t value)
{
    output[0] = (unsigned char) value;
    output[1] = (unsigned char) (value >> 8);
    output[2] = (unsigned char) (value >> 16);
    output[3] = (unsigned char) (value >> 24);
}

static inline void store_put_u64(unsigned char output[8], uint64_t value)
{
    store_put_u32(output, (uint32_t) value);
    store_put_u32(output + 4, (uint32_t) (value >> 32));
}

static inline uint32_t store_get_u32(const unsigned char input[4])
{
    return (uint32_t) input[0]
        | (uint32_t) input[1] << 8
        | (uint32_t) input[2] << 16
        | (uint32_t) input[3] << 24;
}

static inline uint64_t store_get_u64(const unsigned char input[8])
{
    return (uint64_t) store_get_u32(input)
        | (uint64_t) store_get_u32(input + 4) << 32;
}

#endif
