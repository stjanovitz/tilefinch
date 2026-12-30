#ifndef TILEFINCH_INTEGER_MATH_H
#define TILEFINCH_INTEGER_MATH_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline bool tilefinch_checked_add_size(size_t a, size_t b, size_t *out)
{
#if defined(__GNUC__) || defined(__clang__)
    size_t sum = 0;
    if (__builtin_add_overflow(a, b, &sum)) return false;
    if (out != NULL) *out = sum;
    return true;
#else
    if (a > SIZE_MAX - b) return false;
    if (out != NULL) *out = a + b;
    return true;
#endif
}

static inline bool tilefinch_checked_mul_size(size_t a, size_t b, size_t *out)
{
#if defined(__GNUC__) || defined(__clang__)
    size_t product = 0;
    if (__builtin_mul_overflow(a, b, &product)) return false;
    if (out != NULL) *out = product;
    return true;
#else
    if (a != 0 && b > SIZE_MAX / a) return false;
    if (out != NULL) *out = a * b;
    return true;
#endif
}

static inline bool tilefinch_checked_mul_size3(size_t a, size_t b, size_t c,
                                               size_t *out)
{
    size_t ab = 0;
    return tilefinch_checked_mul_size(a, b, &ab)
        && tilefinch_checked_mul_size(ab, c, out);
}

static inline bool tilefinch_checked_mul_add_size(size_t count, size_t elem,
                                                  size_t extra, size_t *out)
{
    size_t product = 0;
    return tilefinch_checked_mul_size(count, elem, &product)
        && tilefinch_checked_add_size(product, extra, out);
}

static inline int32_t tilefinch_saturating_add_i32(int32_t a, int32_t b)
{
#if defined(__GNUC__) || defined(__clang__)
    int32_t sum = 0;
    if (!__builtin_add_overflow(a, b, &sum)) return sum;
    return b > 0 ? INT32_MAX : INT32_MIN;
#else
    int64_t wide = (int64_t) a + (int64_t) b;
    if (wide > INT32_MAX) return INT32_MAX;
    if (wide < INT32_MIN) return INT32_MIN;
    return (int32_t) wide;
#endif
}

static inline int32_t tilefinch_saturating_sub_i32(int32_t a, int32_t b)
{
#if defined(__GNUC__) || defined(__clang__)
    int32_t diff = 0;
    if (!__builtin_sub_overflow(a, b, &diff)) return diff;
    return b < 0 ? INT32_MAX : INT32_MIN;
#else
    int64_t wide = (int64_t) a - (int64_t) b;
    if (wide > INT32_MAX) return INT32_MAX;
    if (wide < INT32_MIN) return INT32_MIN;
    return (int32_t) wide;
#endif
}

static inline bool tilefinch_checked_mul_i32(int32_t a, int32_t b, int32_t *out)
{
#if defined(__GNUC__) || defined(__clang__)
    int32_t product = 0;
    if (__builtin_mul_overflow(a, b, &product)) return false;
    if (out != NULL) *out = product;
    return true;
#else
    int64_t wide = (int64_t) a * (int64_t) b;
    if (wide > INT32_MAX || wide < INT32_MIN) return false;
    if (out != NULL) *out = (int32_t) wide;
    return true;
#endif
}

/* Exact floor(sqrt(value)) with a fixed maximum of sixteen shift/subtract
   rounds. This avoids Allegrex integer division in rounded-shadow pixels. */
static inline uint32_t tilefinch_isqrt_u32(uint32_t value)
{
    uint32_t root = 0;
    uint32_t bit = UINT32_C(1) << 30;
    while (bit > value) bit >>= 2;
    while (bit != 0) {
        if (value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

/* The 64-bit quotient, saturated to int; out of line because it expands to
   a soft 64-bit division on the PSP. Requires denominator > 0. */
int tilefinch_mul_div_int_wide(int value, int multiplier, int denominator);
/* Shared overflow fallback for the outward rounding helpers below.
   Like the truncating fallback, requires denominator > 0. */
int tilefinch_mul_div_round_wide(int value, int multiplier, int denominator,
                               bool round_up);

static inline int tilefinch_mul_div_int(int value, int multiplier,
                                        int denominator)
{
    if (denominator <= 0) return 0;
#if defined(__GNUC__) || defined(__clang__)
    int product = 0;
    if (!__builtin_mul_overflow(value, multiplier, &product)) {
        return product / denominator;
    }
#endif
    return tilefinch_mul_div_int_wide(value, multiplier, denominator);
}

static inline int tilefinch_mul_div_floor_int(int value, int multiplier,
                                              int denominator)
{
    if (denominator <= 0) return 0;
#if defined(__GNUC__) || defined(__clang__)
    int product;
    if (!__builtin_mul_overflow(value, multiplier, &product)) {
        int quotient = product / denominator;
        if (product % denominator < 0) quotient--;
        return quotient;
    }
#endif
    return tilefinch_mul_div_round_wide(value, multiplier, denominator, false);
}

static inline int tilefinch_mul_div_ceil_int(int value, int multiplier,
                                             int denominator)
{
    if (denominator <= 0) return 0;
#if defined(__GNUC__) || defined(__clang__)
    int product;
    if (!__builtin_mul_overflow(value, multiplier, &product)) {
        int quotient = product / denominator;
        if (product % denominator > 0) quotient++;
        return quotient;
    }
#endif
    return tilefinch_mul_div_round_wide(value, multiplier, denominator, true);
}

#endif
