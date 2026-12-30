#ifndef TILEFINCH_HEX_ENCODE_H
#define TILEFINCH_HEX_ENCODE_H

#include <stddef.h>
#include <stdint.h>

/* Fixed-size byte strings; callers reserve two characters per byte and NUL. */
void tilefinch_hex_encode_lower(char *out, const uint8_t *bytes, size_t length);

#endif
