#ifndef TILEFINCH_DATA_URL_H
#define TILEFINCH_DATA_URL_H

#include "tilefinch/budget.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    DATA_URL_NOT_DATA = 0,
    DATA_URL_DECODED,
    DATA_URL_INVALID,
    DATA_URL_TOO_LARGE,
    DATA_URL_NO_MEMORY
} DataUrlDecodeResult;

/* Checks syntax using the image loader's media-type limit, without
   allocating or decoding bytes. A non-data URL is not classified here. */
bool data_url_is_invalid(const char *url, size_t url_length);

/* The Content-Type a fetch of the URL reports: its media type in lower case
   with its parameters as written, or text/plain;charset=US-ASCII when it
   names none that is valid or fits. */
void data_url_content_type(const char *url, size_t url_length,
                           char *output, size_t output_size);

DataUrlDecodeResult data_url_decode(
    Budget *budget, const char *url, size_t url_length,
    size_t maximum_decoded_bytes, unsigned char **data, size_t *length,
    char *media_type, size_t media_type_size);

#endif
