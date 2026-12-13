#include "tilefinch/youtube_subtitles.h"

WebVttBuilder *youtube_subtitles_builder_create(
    Budget *budget, uint64_t minimum_time_us)
{
    return webvtt_builder_create_generated(budget, minimum_time_us, 1200u);
}

WebVttDocument *youtube_subtitles_parse_vtt(
    Budget *budget, const unsigned char *body, size_t length)
{
    if (budget == NULL || body == NULL || length == 0
        || length > WEBVTT_WIRE_LIMIT) return NULL;
    WebVttBuilder *builder = youtube_subtitles_builder_create(
        budget, 0);
    if (builder == NULL) return NULL;
    if (!webvtt_builder_feed(builder, body, length)) {
        webvtt_builder_destroy(builder);
        return NULL;
    }
    return webvtt_builder_finish(builder);
}
