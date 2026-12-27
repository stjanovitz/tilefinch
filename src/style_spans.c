/* The looping span helpers of the style subsystem, defined once (see
   style_internal.h). */

#include "style_values_internal.h"

#include <ctype.h>
#include <string.h>

void style_trim(const char **text, size_t *length)
{
    while (*length != 0 && isspace((unsigned char) **text)) {
        (*text)++;
        (*length)--;
    }
    while (*length != 0 && isspace((unsigned char) (*text)[*length - 1])) {
        (*length)--;
    }
}

static inline unsigned char style_ascii_lower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char) (c | 0x20u) : c;
}

bool style_span_case_equal(const char *text, size_t length,
                           const char *wanted)
{
    size_t i = 0;
    for (; i < length; i++) {
        unsigned char w = (unsigned char) wanted[i];
        if (w == '\0') return false;
        unsigned char t = (unsigned char) text[i];
        if (t != w && style_ascii_lower(t) != style_ascii_lower(w))
            return false;
    }
    return wanted[i] == '\0';
}

const char *style_find_ignoring_case(const char *text, const char *wanted)
{
    for (; text != NULL && *text != '\0'; text++) {
        size_t at = 0;
        while (wanted[at] != '\0' && tolower((unsigned char) text[at])
                                         == (unsigned char) wanted[at]) at++;
        if (wanted[at] == '\0') return text;
    }
    return NULL;
}

bool style_span_contains_text(const char *text, size_t length,
                              const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    if (text == NULL || wanted_length == 0 || wanted_length > length)
        return false;
    for (size_t at = 0; at + wanted_length <= length; at++) {
        if (text[at] == wanted[0]
            && memcmp(text + at, wanted, wanted_length) == 0) return true;
    }
    return false;
}
