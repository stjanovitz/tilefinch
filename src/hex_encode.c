#include "hex_encode.h"
#include "tilefinch_compiler.h"

TILEFINCH_OUT_OF_LINE void tilefinch_hex_encode_lower(
    char *out, const uint8_t *bytes, size_t length)
{
    const char *digits = "0123456789abcdef";
    for (size_t i = 0; i < length; i++) {
        *out++ = digits[bytes[i] >> 4];
        *out++ = digits[bytes[i] & 15u];
    }
    *out = '\0';
}
