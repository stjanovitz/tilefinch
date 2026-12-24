#include "data_url.h"
#include "tilefinch/url.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static int base64_digit(unsigned char value)
{
    if (value >= 'A' && value <= 'Z') return value - 'A';
    if (value >= 'a' && value <= 'z') return value - 'a' + 26;
    if (value >= '0' && value <= '9') return value - '0' + 52;
    if (value == '+') return 62;
    return value == '/' ? 63 : -1;
}

static bool token_equals(const char *start, size_t length, const char *token)
{
    return strlen(token) == length && strncasecmp(start, token, length) == 0;
}

static bool ascii_whitespace(int value)
{
    return value == ' ' || value == '\t' || value == '\n' || value == '\r'
        || value == '\f';
}

/* The next byte of the percent-decoded payload. A '%' that starts no escape
   stands for itself, as in the URL Standard. */
static int payload_next(const unsigned char *payload, size_t length,
                        size_t *at)
{
    int value = payload[(*at)++];
    if (value != '%' || length - *at < 2u) return value;
    int high = tilefinch_hex_digit(payload[*at]);
    int low = tilefinch_hex_digit(payload[*at + 1u]);
    if (high < 0 || low < 0) return value;
    *at += 2u;
    return high * 16 + low;
}

/* Decodes the payload, or only measures it when `output` is NULL. base64 is
   the Infra Standard's forgiving kind, read after percent-decoding:
   whitespace is ignored and the padding may be left out. */
static DataUrlDecodeResult payload_decode(
    const unsigned char *payload, size_t length, bool base64,
    size_t maximum_decoded_bytes, unsigned char *output, size_t *decoded_size)
{
    size_t decoded = 0, digits = 0, padding = 0;
    unsigned accumulator = 0, bits = 0;
    for (size_t at = 0; at < length;) {
        int value = payload_next(payload, length, &at);
        if (base64) {
            if (ascii_whitespace(value)) continue;
            if (value == '=') {
                padding++;
                continue;
            }
            int digit = base64_digit((unsigned char) value);
            if (digit < 0 || padding != 0) return DATA_URL_INVALID;
            digits++;
            accumulator = (accumulator << 6) | (unsigned) digit;
            bits += 6;
            if (bits < 8) continue;
            bits -= 8;
            value = (int) (accumulator >> bits);
            accumulator &= (1u << bits) - 1u;
        }
        if (decoded >= maximum_decoded_bytes) return DATA_URL_TOO_LARGE;
        if (output != NULL) output[decoded] = (unsigned char) value;
        decoded++;
    }
    if (digits % 4 == 1
        || (padding != 0 && (padding > 2 || (digits + padding) % 4 != 0)))
        return DATA_URL_INVALID;
    *decoded_size = decoded;
    return DATA_URL_DECODED;
}

/* Splits a data: URL at its comma. `metadata_end` is where the media type
   and its parameters end: a last parameter "base64" is not one of them. */
static DataUrlDecodeResult data_url_split(
    const char *url, size_t url_length, const char **metadata_end,
    const unsigned char **payload, size_t *payload_length, bool *base64)
{
    if (url_length < 5 || strncasecmp(url, "data:", 5) != 0)
        return DATA_URL_NOT_DATA;
    const char *metadata = url + 5;
    const char *comma = memchr(metadata, ',', url_length - 5u);
    if (comma == NULL) return DATA_URL_INVALID;
    *payload = (const unsigned char *) comma + 1;
    *payload_length = url_length - (size_t) (comma + 1 - url);
    const char *end = comma;
    while (end > metadata && ascii_whitespace(end[-1])) end--;
    const char *last = end;
    while (last > metadata && last[-1] != ';') last--;
    const char *token = last;
    while (token < end && *token == ' ') token++;
    *base64 = last > metadata
        && token_equals(token, (size_t) (end - token), "base64");
    *metadata_end = *base64 ? last - 1 : end;
    return DATA_URL_DECODED;
}

static DataUrlDecodeResult data_url_measure(
    const char *url, size_t url_length, size_t maximum_decoded_bytes,
    const unsigned char **payload, size_t *payload_length,
    size_t *decoded_length, bool *base64,
    char *media_type, size_t media_type_size)
{
    const char *end = NULL;
    DataUrlDecodeResult result = data_url_split(
        url, url_length, &end, payload, payload_length, base64);
    if (result != DATA_URL_DECODED) return result;
    const char *type = url + 5;
    const char *semicolon = memchr(type, ';', (size_t) (end - type));
    if (semicolon != NULL) end = semicolon;
    static const char default_type[] = "text/plain";
    size_t type_length = (size_t) (end - type);
    if (type_length == 0) {
        type = default_type;
        type_length = sizeof(default_type) - 1u;
    }
    if (type_length >= media_type_size) return DATA_URL_INVALID;
    memcpy(media_type, type, type_length);
    media_type[type_length] = '\0';
    return payload_decode(*payload, *payload_length, *base64,
                          maximum_decoded_bytes, NULL, decoded_length);
}

bool data_url_is_invalid(const char *url, size_t url_length)
{
    const unsigned char *payload = NULL;
    size_t payload_length = 0, decoded_length = 0;
    bool base64 = false;
    char media_type[128];
    return url != NULL && data_url_measure(
        url, url_length, url_length, &payload, &payload_length, &decoded_length,
        &base64, media_type, sizeof(media_type)) == DATA_URL_INVALID;
}

void data_url_content_type(const char *url, size_t url_length,
                           char *output, size_t output_size)
{
    static const char fallback[] = "text/plain;charset=US-ASCII";
    if (output == NULL || output_size == 0) return;
    const char *end = NULL;
    const unsigned char *payload = NULL;
    size_t payload_length = 0;
    bool base64 = false;
    snprintf(output, output_size, "%s", fallback);
    if (url == NULL || data_url_split(url, url_length, &end, &payload,
                                      &payload_length, &base64)
                           != DATA_URL_DECODED) return;
    const char *type = url + 5;
    while (type < end && ascii_whitespace(*type)) type++;
    /* Parameters alone qualify the default type. */
    static const char plain[] = "text/plain";
    size_t prefix = type < end && *type == ';' ? sizeof(plain) - 1u : 0u;
    size_t length = (size_t) (end - type);
    const char *semicolon = memchr(type, ';', length);
    size_t essence = semicolon == NULL
        ? length : (size_t) (semicolon - type);
    while (essence != 0 && ascii_whitespace(type[essence - 1u])) essence--;
    const char *slash = memchr(type, '/', essence);
    if (prefix == 0 && (slash == NULL || slash == type
                        || slash == type + essence - 1u)) return;
    if (prefix + length >= output_size) return;
    for (size_t i = 0; i < length; i++)
        if ((unsigned char) type[i] < 0x20u || (unsigned char) type[i] > 0x7eu)
            return;
    memcpy(output, plain, prefix);
    memcpy(output + prefix, type, length);
    output[prefix + length] = '\0';
    for (size_t i = 0; i < prefix + essence; i++)
        output[i] = (char) tolower((unsigned char) output[i]);
}

DataUrlDecodeResult data_url_decode(
    Budget *budget, const char *url, size_t url_length,
    size_t maximum_decoded_bytes, unsigned char **data, size_t *length,
    char *media_type, size_t media_type_size)
{
    if (data != NULL) *data = NULL;
    if (length != NULL) *length = 0;
    if (media_type != NULL && media_type_size != 0) media_type[0] = '\0';
    if (budget == NULL || url == NULL || data == NULL || length == NULL
        || media_type == NULL || media_type_size == 0) return DATA_URL_INVALID;
    const unsigned char *payload = NULL;
    size_t payload_length = 0, decoded_length = 0;
    bool base64 = false;
    DataUrlDecodeResult result = data_url_measure(
        url, url_length, maximum_decoded_bytes, &payload, &payload_length,
        &decoded_length, &base64, media_type, media_type_size);
    if (result != DATA_URL_DECODED) return result;
    unsigned char *decoded = budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, decoded_length + 1);
    if (decoded == NULL) return DATA_URL_NO_MEMORY;
    (void) payload_decode(payload, payload_length, base64, decoded_length,
                          decoded, &decoded_length);
    decoded[decoded_length] = '\0';
    *data = decoded;
    *length = decoded_length;
    return DATA_URL_DECODED;
}
