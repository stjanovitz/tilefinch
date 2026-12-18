#ifndef TILEFINCH_YOUTUBE_SUBTITLES_H
#define TILEFINCH_YOUTUBE_SUBTITLES_H

#include "tilefinch/webvtt.h"

/* The provider's generated timed text can omit the signature and leaves
   short gaps between words. Keep that policy out of ordinary page tracks. */
WebVttBuilder *youtube_subtitles_builder_create(
    Budget *budget, uint64_t minimum_time_us);
WebVttDocument *youtube_subtitles_parse_vtt(
    Budget *budget, const unsigned char *body, size_t length);

#endif
