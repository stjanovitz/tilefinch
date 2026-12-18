#ifndef TILEFINCH_MEDIA_TRACKS_H
#define TILEFINCH_MEDIA_TRACKS_H

#include <stdbool.h>
#include <stdint.h>

/* The native menu needs labels and a single selected URL. Keep all other
   URLs with the source (a page catalog or a provider resolver), never in
   a stream snapshot. */
#define MEDIA_TRACK_LIMIT 6u
#define MEDIA_TRACK_LANGUAGE_CAPACITY 16
#define MEDIA_TRACK_ID_CAPACITY 32
#define MEDIA_TRACK_LABEL_CAPACITY 64
#define MEDIA_CAPTION_URL_CAPACITY 1024

typedef struct {
    char language[MEDIA_TRACK_LANGUAGE_CAPACITY];
    char id[MEDIA_TRACK_ID_CAPACITY];
    char label[MEDIA_TRACK_LABEL_CAPACITY];
    bool authored_default;
    bool automatic;
} MediaTrack;

typedef struct {
    MediaTrack tracks[MEDIA_TRACK_LIMIT];
    uint8_t count;
    int8_t selected; /* -1 when off */
    char url[MEDIA_CAPTION_URL_CAPACITY];
} MediaCaptionSelection;

#endif
