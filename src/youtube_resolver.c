#include "tilefinch/youtube_resolver.h"
#include "tilefinch/utf8_encode.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "tilefinch/fetch.h"
#include "tilefinch/json_scan.h"
#include "tilefinch/media_mp4.h"
#include "tilefinch/platform.h"
#include "tilefinch/request_context.h"
#include "tilefinch/url.h"
#include "tilefinch/youtube_lite.h"
#include "youtube_internal.h"

/*
 * The watch document is fetched only to extract three early config strings --
 * VISITOR_DATA, INNERTUBE_API_KEY and STS -- which sit in the initial ytcfg
 * block, before the large ytInitialPlayerResponse JSON (that comes from a
 * separate player fetch). This cap is a runaway-response guard, not a page-size
 * budget: it must clear the real page with room, not fit it snugly.
 *
 * Two MiB did not. A device cycle observed watch HTML at ~1.84 MiB, and
 * YouTube's A/B experiments vary the embedded JSON enough to cross 2 MiB
 * intermittently, so both resolve attempts in one session lost the coin flip
 * and playback never started. Six MiB is roughly three times the observed size
 * and well clear of that variance. The buffer is freed the moment the three
 * strings are read (below, before the player fetch), so this bounds a transient
 * peak, not steady state, and does not overlap the player response.
 *
 * A streaming scan that stopped once the three keys were found would cap this
 * regardless of page size and retire the class -- the values are first
 * occurrence and early -- but it rests on STS never moving after the stop
 * point across A/B variants, which cannot be proven off-device. The cap is the
 * unconditional fix; streaming stays a backstopped follow-up for when there is
 * device evidence of where the three land.
 */
#define YOUTUBE_WATCH_MAXIMUM_BYTES (6u * 1024u * 1024u)
#define YOUTUBE_PLAYER_MAXIMUM_BYTES (2u * 1024u * 1024u)
#define YOUTUBE_JSON_MAXIMUM_DEPTH 48u
#define YOUTUBE_UNATTESTED_DELIVERY_MAXIMUM_BYTES \
    (UINT64_C(2) * 1024u * 1024u)

#define YOUTUBE_BROWSER_UA \
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) " \
    "AppleWebKit/537.36 (KHTML, like Gecko) " \
    "Chrome/136.0.0.0 Safari/537.36"
#define YOUTUBE_RESOLVER_MAXIMUM_CLIENTS 3u
#define YOUTUBE_EXPIRY_MARGIN_SECONDS 300u
/* A longer stated lifetime is not believed (current URLs live six hours). */
#define YOUTUBE_LIFETIME_MAXIMUM_SECONDS (7u * 24u * 3600u)
/*
 * The ladder is up to five fetches (three client profiles, the watch
 * document, one enriched player request) under a single phase deadline. Each
 * one used to inherit the whole remaining phase budget, so the first attempt
 * could spend all thirty seconds and every later attempt then found the
 * deadline gone. Give each attempt its own ceiling: the ladder still ends at
 * the phase deadline, but no single attempt can consume it, and the request
 * deadline that curl derives its own bounds from stays proportionate to what
 * one attempt is actually worth. */
#define YOUTUBE_RESOLVER_ATTEMPT_TIMEOUT_MS 10000L
/*
 * Resolution runs on the interactive thread. Bound the connect phase, in
 * which libcurl never calls the progress callback and therefore never polls
 * our cancellation callback, to the same three seconds media range reads use.
 */
#define YOUTUBE_RESOLVER_CONNECT_TIMEOUT_MS 3000L

static long youtube_attempt_timeout_ms(long remaining_ms)
{
    return remaining_ms > YOUTUBE_RESOLVER_ATTEMPT_TIMEOUT_MS
        ? YOUTUBE_RESOLVER_ATTEMPT_TIMEOUT_MS : remaining_ms;
}

typedef struct {
    const char *name;
    const char *version;
    const char *header_id;
    const char *user_agent;
    const char *context_fields;
    const char *context_extra;
    bool direct_delivery_requires_enrichment;
} YoutubeClientProfile;

/*
 * Ordered data, deliberately separate from the request machinery. The iOS
 * profile remains a cheap first attempt for clips whose complete selected
 * resources fit inside its current unattested delivery allowance. VisionOS
 * is the final direct and enriched profile because its ordinary media URLs
 * remain usable across the whole resource. Android VR is deliberately absent:
 * its URLs can serve a small prefix and then refuse every later range, which
 * no bounded retry strategy can turn into a complete stream. Profile changes
 * ship as part of a signed Tilefinch release; mutable page data cannot rewrite
 * native request identities.
 */
static const YoutubeClientProfile youtube_client_profiles[] = {
    {
        "IOS", "20.10.4", "5",
        "com.google.ios.youtube/20.10.4 "
        "(iPhone16,2; U; CPU iOS 18_3 like Mac OS X;)",
        "\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\","
        "\"osName\":\"iPhone\",\"osVersion\":\"18.3.1.22D72\"",
        "",
        true
    },
    {
        "WEB_EMBEDDED_PLAYER", "2.20260708.00.00", "56",
        YOUTUBE_BROWSER_UA,
        "\"clientScreen\":\"EMBED\"",
        ",\"thirdParty\":{\"embedUrl\":\"https://www.reddit.com/\"}",
        false
    },
    {
        "VISIONOS", "1.02", "101",
        "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) "
        "AppleWebKit/605.1.15 (KHTML, like Gecko) "
        "Version/26.0 Safari/605.1.15",
        "\"deviceMake\":\"Apple\","
        "\"deviceModel\":\"RealityDevice17,1\","
        "\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"",
        "",
        false
    }
};
_Static_assert(
    sizeof(youtube_client_profiles) / sizeof(youtube_client_profiles[0])
        <= YOUTUBE_RESOLVER_MAXIMUM_CLIENTS,
    "YouTube client ladder exceeds its bounded attempt policy");

/* A cursor over untrusted provider JSON (tilefinch/json_scan.h). */
typedef JsonCursor YoutubeJson;

typedef struct {
    int itag;
    int width;
    int height;
    int audio_channels;
    uint64_t duration_ms;
    uint64_t content_length;
    uint64_t bitrate;
    char url[YOUTUBE_MEDIA_URL_CAPACITY];
    char mime[YOUTUBE_MIME_CAPACITY];
    MediaTrack audio_track;
    /* Carries drmFamilies: its bytes are encrypted, never selectable. */
    bool drm;
    /* A member did not fit its bound or was not a plain unsigned number:
       this format is skipped, the rest of the inventory still counts. */
    bool unusable;
} YoutubeFormat;

typedef struct {
    YoutubeStream parsed;
    YoutubeFormat selected;
    YoutubeFormat selected_audio;
    YoutubeFormat adaptive_video;
} YoutubePlayerParseScratch;

static bool youtube_find_key(const char *json, size_t length,
                             const char *wanted, YoutubeJson *value);
static bool youtube_object_span(YoutubeJson value,
                                const char **start, size_t *length);

static bool youtube_language_tag_safe(const char *value)
{
    if (value == NULL || value[0] == '\0') return false;
    size_t length = 0;
    for (const unsigned char *at = (const unsigned char *) value;
         *at != '\0'; at++, length++) {
        if (length >= MEDIA_TRACK_LANGUAGE_CAPACITY - 1u
            || (!isalnum(*at) && *at != '-')) return false;
    }
    return length >= 2u;
}

static bool youtube_track_preferences_copy(
    YoutubeTrackPreferences *destination,
    const YoutubeTrackPreferences *source)
{
    if (destination == NULL) return false;
    *destination = (YoutubeTrackPreferences) {0};
    if (source == NULL) return true;
    if ((source->audio_language[0] != '\0'
         && !youtube_language_tag_safe(source->audio_language))
        || (source->caption_language[0] != '\0'
            && !youtube_language_tag_safe(source->caption_language))
        || (source->alternate_language[0] != '\0'
            && !youtube_language_tag_safe(source->alternate_language))
        || !youtube_header_value_safe(source->audio_track_id)
        || !youtube_header_value_safe(source->caption_track_id)
        || strlen(source->audio_track_id)
             >= sizeof(destination->audio_track_id)
        || strlen(source->caption_track_id)
             >= sizeof(destination->caption_track_id)) return false;
    snprintf(destination->audio_language,
             sizeof(destination->audio_language), "%s",
             source->audio_language);
    snprintf(destination->caption_language,
             sizeof(destination->caption_language), "%s",
             source->caption_language);
    snprintf(destination->alternate_language,
             sizeof(destination->alternate_language), "%s",
             source->alternate_language);
    snprintf(destination->audio_track_id,
             sizeof(destination->audio_track_id), "%s",
             source->audio_track_id);
    snprintf(destination->caption_track_id,
             sizeof(destination->caption_track_id), "%s",
             source->caption_track_id);
    destination->prefer_original_audio = source->prefer_original_audio;
    destination->caption_same_as_audio = source->caption_same_as_audio;
    return true;
}

bool youtube_direct_delivery_admitted(
    const char *client_name, const YoutubeStream *stream)
{
    if (client_name == NULL || stream == NULL) return false;
    const YoutubeClientProfile *profile = NULL;
    for (size_t i = 0;
         i < sizeof(youtube_client_profiles)
               / sizeof(youtube_client_profiles[0]);
         i++) {
        if (strcmp(youtube_client_profiles[i].name, client_name) == 0) {
            profile = &youtube_client_profiles[i];
            break;
        }
    }
    if (profile == NULL) return false;
    if (stream->live_hls) return true;
    if (!profile->direct_delivery_requires_enrichment) return true;
    if (stream->content_length == 0
        || stream->content_length
             > YOUTUBE_UNATTESTED_DELIVERY_MAXIMUM_BYTES) {
        return false;
    }
    return !stream->split_streams
        || (stream->audio_content_length != 0
            && stream->audio_content_length
                 <= YOUTUBE_UNATTESTED_DELIVERY_MAXIMUM_BYTES);
}

/* One value nested `depth` levels into the response, skipped within the
   response's nesting bound. */
static bool json_skip_value(YoutubeJson *json, unsigned depth)
{
    return depth < YOUTUBE_JSON_MAXIMUM_DEPTH
        && json_scan_skip_value(json, YOUTUBE_JSON_MAXIMUM_DEPTH - depth);
}

static bool json_unsigned_value(YoutubeJson *json, uint64_t *value)
{
    json_scan_space(json);
    char text[32];
    if (json->at < json->end && *json->at == '"') {
        if (!json_scan_string(json, text, sizeof(text))) return false;
    } else {
        const char *start = json->at;
        while (json->at < json->end
               && isdigit((unsigned char) *json->at)) json->at++;
        size_t length = (size_t) (json->at - start);
        if (length == 0 || length >= sizeof(text)) return false;
        memcpy(text, start, length);
        text[length] = '\0';
    }
    char *end = NULL;
    errno = 0;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno == ERANGE || end == NULL || *end != '\0') return false;
    *value = (uint64_t) parsed;
    return true;
}

static bool json_boolean_value(YoutubeJson *json, bool *value)
{
    if (json == NULL || value == NULL) return false;
    json_scan_space(json);
    size_t remaining = (size_t) (json->end - json->at);
    size_t length = remaining >= 4u
        && memcmp(json->at, "true", 4u) == 0 ? 4u
        : remaining >= 5u
          && memcmp(json->at, "false", 5u) == 0 ? 5u : 0u;
    if (length == 0) return false;
    YoutubeJson after = {json->at + length, json->end};
    json_scan_space(&after);
    if (after.at < after.end
        && strchr(",}]", *after.at) == NULL) return false;
    *value = length == 4u;
    json->at += length;
    return true;
}

static void youtube_track_language_from_id(MediaTrack *track)
{
    if (track == NULL || track->id[0] == '\0'
        || track->language[0] != '\0') return;
    size_t length = strcspn(track->id, ".");
    if (length == 0 || length >= sizeof(track->language)) return;
    memcpy(track->language, track->id, length);
    track->language[length] = '\0';
}

typedef struct {
    const char *tag;
    const char *label;
} YoutubeLanguageLabel;

/* Provider payloads normally carry a localized display name, but some track
   inventories expose only a BCP-47 code. Keep that failure user-facing while
   remaining fixed-size and allocation-free. Unknown tags still fail soft to
   the provider code rather than being mislabeled. */
static void youtube_track_apply_friendly_language_label(MediaTrack *track,
                                                        const char *fallback)
{
    if (track == NULL) return;
    size_t primary_length = strcspn(track->language, "-");
    bool label_is_code = track->label[0] == '\0'
        || strcasecmp(track->label, track->language) == 0
        || (primary_length != 0u
            && strlen(track->label) == primary_length
            && strncasecmp(track->label, track->language,
                           primary_length) == 0);
    if (!label_is_code) return;
    static const YoutubeLanguageLabel labels[] = {
        {"ar", "Arabic"}, {"bn", "Bengali"}, {"cs", "Czech"},
        {"da", "Danish"}, {"de", "German"}, {"en", "English"},
        {"es", "Spanish"}, {"fa", "Persian"}, {"fi", "Finnish"},
        {"fr", "French"}, {"he", "Hebrew"}, {"hi", "Hindi"},
        {"id", "Indonesian"}, {"it", "Italian"},
        {"ja", "Japanese"}, {"ko", "Korean"}, {"nl", "Dutch"},
        {"pl", "Polish"}, {"pt", "Portuguese"},
        {"ru", "Russian"}, {"sv", "Swedish"}, {"th", "Thai"},
        {"tr", "Turkish"}, {"uk", "Ukrainian"}, {"ur", "Urdu"},
        {"vi", "Vietnamese"}, {"zh", "Chinese"}
    };
    for (size_t at = 0; at < sizeof(labels) / sizeof(labels[0]); at++) {
        if (strlen(labels[at].tag) == primary_length
            && strncasecmp(track->language, labels[at].tag,
                           primary_length) == 0) {
            snprintf(track->label, sizeof(track->label), "%s",
                     labels[at].label);
            return;
        }
    }
    snprintf(track->label, sizeof(track->label), "%s",
             track->language[0] == '\0' ? fallback : track->language);
}

static bool youtube_parse_audio_track_value(
    YoutubeJson *json, MediaTrack *track)
{
    const char *object = NULL;
    size_t length = 0;
    YoutubeJson value;
    if (json == NULL || track == NULL
        || !youtube_object_span(*json, &object, &length)) return false;
    YoutubeJson skip = *json;
    if (!json_skip_value(&skip, 1)) return false;
    *json = skip;
    memset(track, 0, sizeof(*track));
    if (youtube_find_key(object, length, "id", &value))
        (void) json_scan_string(&value, track->id, sizeof(track->id));
    if (youtube_find_key(object, length, "displayName", &value))
        (void) json_scan_string(&value, track->label, sizeof(track->label));
    if (youtube_find_key(object, length, "audioIsDefault", &value))
        (void) json_boolean_value(&value, &track->authored_default);
    youtube_track_language_from_id(track);
    youtube_track_apply_friendly_language_label(track, "Audio");
    return true;
}

static bool youtube_parse_format(YoutubeJson *json, YoutubeFormat *format)
{
    memset(format, 0, sizeof(*format));
    json_scan_space(json);
    if (json->at >= json->end || *json->at++ != '{') return false;
    json_scan_space(json);
    if (json->at < json->end && *json->at == '}') {
        json->at++;
        return true;
    }
    while (json->at < json->end) {
        char key[64];
        if (!json_scan_member_key(json, key, sizeof(key))) return false;
        uint64_t number = 0;
        YoutubeJson member = *json;
        if (strcmp(key, "url") == 0) {
            if (!json_scan_string(json, format->url, sizeof(format->url))) {
                *json = member;
                if (!json_skip_value(json, 1)) return false;
                format->unusable = true;
            }
        } else if (strcmp(key, "mimeType") == 0) {
            if (!json_scan_string(json, format->mime, sizeof(format->mime))) {
                *json = member;
                if (!json_skip_value(json, 1)) return false;
                format->unusable = true;
            }
        } else if (strcmp(key, "itag") == 0
                   || strcmp(key, "width") == 0
                   || strcmp(key, "height") == 0
                   || strcmp(key, "bitrate") == 0
                   || strcmp(key, "audioChannels") == 0
                   || strcmp(key, "contentLength") == 0
                   || strcmp(key, "approxDurationMs") == 0) {
            if (!json_unsigned_value(json, &number)) {
                *json = member;
                if (!json_skip_value(json, 1)) return false;
                format->unusable = true;
                number = 0;
            }
            if (strcmp(key, "itag") == 0 && number <= INT_MAX)
                format->itag = (int) number;
            else if (strcmp(key, "width") == 0 && number <= INT_MAX)
                format->width = (int) number;
            else if (strcmp(key, "height") == 0 && number <= INT_MAX)
                format->height = (int) number;
            else if (strcmp(key, "bitrate") == 0)
                format->bitrate = number;
            else if (strcmp(key, "audioChannels") == 0
                     && number <= INT_MAX)
                format->audio_channels = (int) number;
            else if (strcmp(key, "contentLength") == 0)
                format->content_length = number;
            else if (strcmp(key, "approxDurationMs") == 0)
                format->duration_ms = number;
        } else if (strcmp(key, "audioTrack") == 0) {
            if (!youtube_parse_audio_track_value(
                    json, &format->audio_track)) return false;
        } else if (strcmp(key, "drmFamilies") == 0) {
            format->drm = true;
            if (!json_skip_value(json, 1)) return false;
        } else if (!json_skip_value(json, 1)) {
            return false;
        }
        json_scan_space(json);
        if (json->at < json->end && *json->at == '}') {
            json->at++;
            return true;
        }
        if (json->at >= json->end || *json->at++ != ',') return false;
        json_scan_space(json);
    }
    return false;
}

static bool youtube_mime_has_exact_codec(
    const char *mime, const char *codec)
{
    if (mime == NULL || codec == NULL || codec[0] == '\0') return false;
    size_t length = strlen(codec);
    const char *at = mime;
    while ((at = strstr(at, codec)) != NULL) {
        unsigned char before = at == mime
            ? '\0' : (unsigned char) at[-1];
        unsigned char after = (unsigned char) at[length];
        bool left_boundary = at == mime || before == '"' || before == ','
            || before == ';' || isspace(before);
        bool right_boundary = after == '\0' || after == '"'
            || after == ',' || after == ';' || isspace(after);
        if (left_boundary && right_boundary) return true;
        at += length;
    }
    return false;
}

/*
 * The firmware path is intentionally narrower than generic AVC:
 * Baseline is admitted only at PSP-screen geometry, Main is admitted through
 * 640x360 or bounded 272x480 portrait, and both stop at level 3.0.
 * The optional software path adds High
 * profile only through its device-proven 432x240 ceiling.
 */
static bool youtube_psp_avc_codec_supported(
    const char *mime, int width, int height)
{
    if (mime == NULL || width <= 0 || height <= 0
        || !media_h264_psp_dimensions_supported(
               (unsigned) width, (unsigned) height)) return false;
    for (const char *at = mime; (at = strstr(at, "avc1.")) != NULL; at++) {
        unsigned char before = at == mime ? '\0' : (unsigned char) at[-1];
        bool left_boundary = at == mime || before == '"' || before == ','
            || before == ';' || isspace(before);
        if (!left_boundary) continue;
        unsigned value = 0;
        bool valid = true;
        for (size_t i = 0; i < 6u; i++) {
            int digit = at[5u + i] >= '0' && at[5u + i] <= '9'
                ? at[5u + i] - '0'
                : at[5u + i] >= 'A' && at[5u + i] <= 'F'
                ? at[5u + i] - 'A' + 10
                : at[5u + i] >= 'a' && at[5u + i] <= 'f'
                ? at[5u + i] - 'a' + 10 : -1;
            if (digit < 0) {
                valid = false;
                break;
            }
            value = (value << 4u) | (unsigned) digit;
        }
        if (!valid) continue;
        unsigned char after = (unsigned char) at[11];
        bool right_boundary = after == '\0' || after == '"' || after == ','
            || after == ';' || isspace(after);
        if (!right_boundary) continue;
        unsigned profile = value >> 16u;
        unsigned level = value & 0xffu;
        bool wide = width > 480 || height > 272;
        bool firmware = profile == 77u || (profile == 66u && !wide);
        bool software = profile == 100u
            && width <= 432 && height <= 240;
        return level != 0 && level <= 30u && (firmware || software);
    }
    return false;
}

static unsigned youtube_video_route_rank(const YoutubeFormat *format)
{
    uint8_t profile = 0;
    MediaH264DecoderRoute route = media_h264_codec_string_decoder_route(
        format == NULL ? NULL : format->mime, &profile);
    (void) profile;
    return route == MEDIA_H264_DECODER_ROUTE_PSP_FIRMWARE ? 2u
        : route == MEDIA_H264_DECODER_ROUTE_HIGH_EXTENSION ? 1u : 0u;
}

static int youtube_video_quality(const YoutubeFormat *format)
{
    return format->width < format->height ? format->width : format->height;
}

static bool youtube_video_format_better(
    const YoutubeFormat *candidate, const YoutubeFormat *selected)
{
    if (selected->url[0] == '\0') return true;
    int candidate_quality = youtube_video_quality(candidate);
    int selected_quality = youtube_video_quality(selected);
    if (candidate_quality != selected_quality)
        return candidate_quality > selected_quality;
    unsigned candidate_rank = youtube_video_route_rank(candidate);
    unsigned selected_rank = youtube_video_route_rank(selected);
    if (candidate_rank != selected_rank) return candidate_rank > selected_rank;
    return candidate->bitrate > selected->bitrate;
}

static bool youtube_format_supported(const YoutubeFormat *format,
                                     int maximum_height)
{
    return format->url[0] != '\0'
        && format->content_length != 0
        && format->width > 0 && format->height > 0
        && youtube_video_quality(format) <= maximum_height
        && strstr(format->mime, "video/mp4") != NULL
        && youtube_psp_avc_codec_supported(
            format->mime, format->width, format->height)
        && youtube_mime_has_exact_codec(
            format->mime, "mp4a.40.2");
}

static bool youtube_video_format_supported(
    const YoutubeFormat *format, int maximum_height)
{
    return format->url[0] != '\0'
        && format->content_length != 0
        && format->width > 0 && format->height > 0
        && youtube_video_quality(format) <= maximum_height
        && strstr(format->mime, "video/mp4") != NULL
        && youtube_psp_avc_codec_supported(
            format->mime, format->width, format->height)
        && strstr(format->mime, "mp4a") == NULL;
}

static bool youtube_audio_format_supported(const YoutubeFormat *format)
{
    return format->url[0] != '\0'
        && format->content_length != 0
        && strstr(format->mime, "audio/mp4") != NULL
        && youtube_mime_has_exact_codec(
            format->mime, "mp4a.40.2")
        && (format->audio_channels == 0
            || format->audio_channels <= 2);
}

/* Exact normalized BCP-47 matches outrank primary-language fallbacks. The
   parser already bounds both strings, so this stays allocation-free. */
static unsigned youtube_language_match_rank(const char *candidate,
                                            const char *preferred)
{
    if (candidate == NULL || preferred == NULL
        || candidate[0] == '\0' || preferred[0] == '\0') return 0;
    if (!youtube_language_tag_safe(candidate)
        || !youtube_language_tag_safe(preferred)) return 0;
    if (strcasecmp(candidate, preferred) == 0) return 2;
    size_t candidate_primary = strcspn(candidate, "-");
    size_t preferred_primary = strcspn(preferred, "-");
    return candidate_primary == preferred_primary
            && candidate_primary != 0
            && strncasecmp(candidate, preferred, candidate_primary) == 0
        ? 1u : 0u;
}

static unsigned youtube_audio_track_rank(
    const MediaTrack *track, const YoutubeTrackPreferences *preferences)
{
    if (track == NULL) return 0;
    if (preferences != NULL && preferences->audio_track_id[0] != '\0'
        && strcmp(track->id, preferences->audio_track_id) == 0) return 100u;
    unsigned alternate = preferences == NULL ? 0u
        : youtube_language_match_rank(
              track->language, preferences->alternate_language);
    if (preferences != NULL && preferences->prefer_original_audio) {
        if (track->authored_default) return 90u;
        return alternate == 2u ? 80u : alternate == 1u ? 70u : 0u;
    }
    unsigned preferred = preferences == NULL ? 0u
        : youtube_language_match_rank(
              track->language, preferences->audio_language);
    if (preferred == 2u) return 90u;
    if (preferred == 1u) return 80u;
    if (alternate == 2u) return 70u;
    if (alternate == 1u) return 60u;
    return track->authored_default ? 50u : 0u;
}

static unsigned youtube_audio_preference_rank(
    const YoutubeFormat *format, const YoutubeTrackPreferences *preferences)
{
    return format == NULL
        ? 0u : youtube_audio_track_rank(&format->audio_track, preferences);
}

static bool youtube_audio_format_better(
    const YoutubeFormat *candidate, const YoutubeFormat *selected,
    const YoutubeTrackPreferences *preferences)
{
    if (selected == NULL || selected->url[0] == '\0') return true;
    unsigned candidate_rank = youtube_audio_preference_rank(
        candidate, preferences);
    unsigned selected_rank = youtube_audio_preference_rank(
        selected, preferences);
    return candidate_rank != selected_rank
        ? candidate_rank > selected_rank
        : candidate->bitrate > selected->bitrate;
}

static bool youtube_track_equivalent(const MediaTrack *left,
                                     const MediaTrack *right)
{
    if (left == NULL || right == NULL) return false;
    if (left->id[0] != '\0' && strcmp(left->id, right->id) == 0) return true;
    return left->language[0] != '\0' && right->language[0] != '\0'
        && strcasecmp(left->language, right->language) == 0
        && left->automatic == right->automatic
        && left->authored_default == right->authored_default
        && strcasecmp(left->label, right->label) == 0;
}

static void youtube_retain_ranked_track(
    MediaTrack tracks[MEDIA_TRACK_LIMIT], uint8_t *count,
    const MediaTrack *track, unsigned rank,
    const YoutubeTrackPreferences *preferences)
{
    if (tracks == NULL || count == NULL || track == NULL
        || track->id[0] == '\0') return;
    for (size_t at = 0; at < *count; at++) {
        if (youtube_track_equivalent(&tracks[at], track)) {
            unsigned existing = youtube_audio_track_rank(
                &tracks[at], preferences);
            if (rank <= existing) return;
            if (at + 1u < *count)
                memmove(&tracks[at], &tracks[at + 1u],
                        ((size_t) *count - at - 1u) * sizeof(tracks[0]));
            (*count)--;
            break;
        }
    }
    size_t insert = 0;
    while (insert < *count) {
        unsigned existing = youtube_audio_track_rank(
            &tracks[insert], preferences);
        if (rank > existing) break;
        insert++;
    }
    if (insert >= MEDIA_TRACK_LIMIT) return;
    size_t retained = *count < MEDIA_TRACK_LIMIT
        ? (size_t) *count + 1u : MEDIA_TRACK_LIMIT;
    if (insert + 1u < retained)
        memmove(&tracks[insert + 1u], &tracks[insert],
                (retained - insert - 1u) * sizeof(tracks[0]));
    tracks[insert] = *track;
    *count = (uint8_t) retained;
}

static void youtube_add_audio_track(
    YoutubeStream *stream, const MediaTrack *track,
    const YoutubeTrackPreferences *preferences)
{
    if (stream == NULL) return;
    youtube_retain_ranked_track(
        stream->audio_tracks, &stream->audio_track_count, track,
        youtube_audio_track_rank(track, preferences), preferences);
}

static bool youtube_parse_formats(
    YoutubeJson *json, int maximum_height, bool adaptive,
    YoutubeFormat *selected, YoutubeFormat *selected_audio,
    YoutubeStream *stream, const YoutubeTrackPreferences *preferences)
{
    json_scan_space(json);
    if (json->at >= json->end || *json->at++ != '[') return false;
    json_scan_space(json);
    if (json->at < json->end && *json->at == ']') {
        json->at++;
        return true;
    }
    while (json->at < json->end) {
        YoutubeFormat candidate;
        if (!youtube_parse_format(json, &candidate)) return false;
        if (candidate.drm) {
            /* Encrypted: neither a picture nor an audio track choice. */
        } else if (candidate.unusable) {
            /* Oversized or odd member: only this format is lost. */
        } else if (!adaptive
            && youtube_format_supported(&candidate, maximum_height)
            && youtube_video_format_better(&candidate, selected)) {
            *selected = candidate;
        } else if (adaptive
                   && youtube_video_format_supported(
                       &candidate, maximum_height)
                   && youtube_video_format_better(&candidate, selected)) {
            *selected = candidate;
        } else if (adaptive && selected_audio != NULL
                   && youtube_audio_format_supported(&candidate)) {
            youtube_add_audio_track(
                stream, &candidate.audio_track, preferences);
            if (youtube_audio_format_better(
                    &candidate, selected_audio, preferences))
                *selected_audio = candidate;
        }
        json_scan_space(json);
        if (json->at < json->end && *json->at == ']') {
            json->at++;
            return true;
        }
        if (json->at >= json->end || *json->at++ != ',') return false;
        json_scan_space(json);
    }
    return false;
}

/* Whether `wanted` has the plain form the fast search below handles: short
   enough for its decoder and free of quotes, backslashes and controls. */
static bool youtube_key_plain(const char *wanted, size_t wanted_length)
{
    if (wanted_length == 0 || wanted_length >= 95u) return false;
    for (size_t i = 0; i < wanted_length; i++) {
        unsigned char byte = (unsigned char) wanted[i];
        if (byte < 0x20u || byte == '"' || byte == '\\') return false;
    }
    return true;
}

#define YOUTUBE_PLAIN_KEY_LIMIT 8u

/* The first `"<key>":` of each plain key in one pass over `json` (at most
   YOUTUBE_PLAIN_KEY_LIMIT keys). A plain key is the decoded value of a
   string only if the string's bytes before its first backslash equal the
   key's prefix, so the common prefix is compared in place: a full match
   followed by the closing quote is the literal key; a backslash within the
   key's length may still decode to it and takes the full decoder; anything
   else cannot match. Per key the result is what a separate search would
   find. This replaces an escape-decoding copy at every quote of a response
   up to several MiB, once per key. */
static void youtube_find_plain_keys(const char *json, size_t length,
                                    const char *const *keys, size_t count,
                                    YoutubeJson *values, bool *found)
{
    size_t lengths[YOUTUBE_PLAIN_KEY_LIMIT];
    if (count > YOUTUBE_PLAIN_KEY_LIMIT) count = YOUTUBE_PLAIN_KEY_LIMIT;
    for (size_t k = 0; k < count; k++) {
        lengths[k] = strlen(keys[k]);
        found[k] = false;
    }
    size_t remaining = count;
    const char *at = json, *end = json + length;
    while (remaining != 0 && at < end) {
        const char *quote = memchr(at, '"', (size_t) (end - at));
        if (quote == NULL) return;
        const char *text = quote + 1;
        size_t available = (size_t) (end - text);
        for (size_t k = 0; k < count; k++) {
            if (found[k]) continue;
            size_t wanted_length = lengths[k];
            const char *wanted = keys[k];
            size_t common = 0;
            while (common < wanted_length && common < available
                   && text[common] == wanted[common]) common++;
            bool candidate = common < available
                && ((common == wanted_length && text[common] == '"')
                    || (common < wanted_length && text[common] == '\\'));
            if (!candidate) continue;
            YoutubeJson probe = {quote, end};
            char key[96];
            if (json_scan_string(&probe, key, sizeof(key))
                && strlen(key) == wanted_length
                && memcmp(key, wanted, wanted_length) == 0) {
                json_scan_space(&probe);
                if (probe.at < probe.end && *probe.at++ == ':') {
                    values[k] = probe;
                    found[k] = true;
                    remaining--;
                }
            }
        }
        at = quote + 1;
    }
}

static bool youtube_find_key(const char *json, size_t length,
                             const char *wanted, YoutubeJson *value)
{
    size_t wanted_length = strlen(wanted);
    if (youtube_key_plain(wanted, wanted_length)) {
        bool found = false;
        youtube_find_plain_keys(json, length, &wanted, 1, value, &found);
        return found;
    }
    YoutubeJson cursor = {json, json + length};
    while (cursor.at < cursor.end) {
        const char *quote = memchr(
            cursor.at, '"', (size_t) (cursor.end - cursor.at));
        if (quote == NULL) return false;
        cursor.at = quote;
        YoutubeJson probe = cursor;
        char key[96];
        if (json_scan_string(&probe, key, sizeof(key))
            && strlen(key) == wanted_length
            && memcmp(key, wanted, wanted_length) == 0) {
            json_scan_space(&probe);
            if (probe.at < probe.end && *probe.at++ == ':') {
                *value = probe;
                return true;
            }
        }
        cursor.at = quote + 1;
    }
    return false;
}

static bool youtube_object_span(YoutubeJson value,
                                const char **start, size_t *length)
{
    if (start == NULL || length == NULL) return false;
    json_scan_space(&value);
    if (value.at >= value.end || *value.at != '{') return false;
    const char *object_start = value.at;
    if (!json_skip_value(&value, 0)) return false;
    *start = object_start;
    *length = (size_t) (value.at - object_start);
    return true;
}

static bool youtube_ascii_contains(const char *text, const char *wanted)
{
    if (text == NULL || wanted == NULL || wanted[0] == '\0') return false;
    size_t wanted_length = strlen(wanted);
    for (const char *at = text; *at != '\0'; at++) {
        size_t i = 0;
        while (i < wanted_length && at[i] != '\0'
               && tolower((unsigned char) at[i])
                    == tolower((unsigned char) wanted[i])) {
            i++;
        }
        if (i == wanted_length) return true;
    }
    return false;
}

/* Caption tracks are served by the timed-text endpoint on the YouTube web
   hosts. Any other youtube.com subdomain (accounts.youtube.com among them)
   is not a caption source, for the track list or a redirect. */
bool youtube_caption_url_supported(const char *value)
{
    static const char path[] = "/api/timedtext";
    TilefinchUrl url;
    return value != NULL && tilefinch_url_parse(value, &url)
        && url.scheme == TILEFINCH_URL_SCHEME_HTTPS && url.port == 443
        && !url.ipv6_literal && !url.has_fragment
        && (youtube_host_is(&url, "www.youtube.com")
            || youtube_host_is(&url, "m.youtube.com")
            || youtube_host_is(&url, "youtube.com"))
        && url.path_length == sizeof(path) - 1u
        && memcmp(url.value + url.path_offset, path, sizeof(path) - 1u) == 0;
}

static void youtube_caption_label(
    YoutubeJson value, char label[MEDIA_TRACK_LABEL_CAPACITY])
{
    const char *object = NULL;
    size_t length = 0;
    YoutubeJson text;
    if (youtube_object_span(value, &object, &length)
        && youtube_find_key(object, length, "simpleText", &text)) {
        (void) json_scan_string_copy(&text, label, MEDIA_TRACK_LABEL_CAPACITY,
                                     JSON_SCAN_TRUNCATE, NULL);
        return;
    }
    YoutubeJson runs;
    if (object == NULL || !youtube_find_key(object, length, "runs", &runs))
        return;
    json_scan_space(&runs);
    if (runs.at >= runs.end || *runs.at++ != '[') return;
    size_t used = 0u;
    while (runs.at < runs.end && used + 1u < MEDIA_TRACK_LABEL_CAPACITY) {
        json_scan_space(&runs);
        if (runs.at < runs.end && *runs.at == ']') break;
        const char *run = NULL;
        size_t run_length = 0u;
        YoutubeJson after = runs;
        if (!youtube_object_span(runs, &run, &run_length)
            || !json_skip_value(&after, 1)) return;
        if (youtube_find_key(run, run_length, "text", &text)) {
            char part[MEDIA_TRACK_LABEL_CAPACITY];
            if (json_scan_string_copy(&text, part, sizeof(part),
                                      JSON_SCAN_TRUNCATE, NULL)) {
                size_t available = MEDIA_TRACK_LABEL_CAPACITY - used - 1u;
                size_t copy = strlen(part);
                if (copy > available)
                    copy = tilefinch_utf8_complete_prefix(part, available);
                memcpy(label + used, part, copy);
                used += copy;
                label[used] = '\0';
            }
        }
        runs = after;
        json_scan_space(&runs);
        if (runs.at < runs.end && *runs.at == ',') runs.at++;
        else if (runs.at >= runs.end || *runs.at != ']') return;
    }
}

static unsigned youtube_caption_track_rank(
    const MediaTrack *track, const YoutubeTrackPreferences *preferences,
    const char *preferred)
{
    if (track == NULL) return 0u;
    if (preferences != NULL && preferences->caption_track_id[0] != '\0'
        && strcmp(track->id, preferences->caption_track_id) == 0) return 100u;
    unsigned match = youtube_language_match_rank(track->language, preferred);
    if (match == 2u) return track->automatic ? 85u : 90u;
    if (match == 1u) return track->automatic ? 75u : 80u;
    match = preferences == NULL ? 0u : youtube_language_match_rank(
        track->language, preferences->alternate_language);
    if (match == 2u) return track->automatic ? 65u : 70u;
    if (match == 1u) return track->automatic ? 55u : 60u;
    return 0u;
}

static void youtube_retain_caption_track(
    YoutubeStream *stream, const MediaTrack *track,
    const char *url, YoutubeCaptionCatalog *catalog,
    const YoutubeTrackPreferences *preferences, const char *preferred)
{
    if (stream == NULL || track == NULL || track->id[0] == '\0'
        || url == NULL || url[0] == '\0') return;
    unsigned rank = youtube_caption_track_rank(track, preferences, preferred);
    for (size_t at = 0; at < stream->captions.count; at++) {
        if (!youtube_track_equivalent(&stream->captions.tracks[at], track))
            continue;
        unsigned existing = youtube_caption_track_rank(
            &stream->captions.tracks[at], preferences, preferred);
        if (rank <= existing) return;
        if (at + 1u < stream->captions.count)
            memmove(&stream->captions.tracks[at],
                    &stream->captions.tracks[at + 1u],
                    ((size_t) stream->captions.count - at - 1u)
                        * sizeof(stream->captions.tracks[0]));
        if (catalog != NULL && at + 1u < catalog->count) {
            memmove(&catalog->ids[at], &catalog->ids[at + 1u],
                    ((size_t) catalog->count - at - 1u)
                        * sizeof(catalog->ids[0]));
            memmove(&catalog->urls[at], &catalog->urls[at + 1u],
                    ((size_t) catalog->count - at - 1u)
                        * sizeof(catalog->urls[0]));
        }
        if (catalog != NULL && catalog->count != 0) catalog->count--;
        stream->captions.count--;
        break;
    }
    size_t insert = 0;
    while (insert < stream->captions.count
           && rank <= youtube_caption_track_rank(
               &stream->captions.tracks[insert], preferences, preferred))
        insert++;
    if (insert >= MEDIA_TRACK_LIMIT) return;
    size_t retained = stream->captions.count < MEDIA_TRACK_LIMIT
        ? (size_t) stream->captions.count + 1u : MEDIA_TRACK_LIMIT;
    if (insert + 1u < retained)
        memmove(&stream->captions.tracks[insert + 1u],
                &stream->captions.tracks[insert],
                (retained - insert - 1u)
                    * sizeof(stream->captions.tracks[0]));
    stream->captions.tracks[insert] = *track;
    stream->captions.count = (uint8_t) retained;
    if (catalog != NULL) {
        if (insert + 1u < retained) {
            memmove(&catalog->ids[insert + 1u], &catalog->ids[insert],
                    (retained - insert - 1u)
                        * sizeof(catalog->ids[0]));
            memmove(&catalog->urls[insert + 1u], &catalog->urls[insert],
                    (retained - insert - 1u)
                        * sizeof(catalog->urls[0]));
        }
        snprintf(catalog->ids[insert], sizeof(catalog->ids[insert]), "%s",
                 track->id);
        snprintf(catalog->urls[insert], sizeof(catalog->urls[insert]), "%s",
                 url);
        catalog->count = (uint8_t) retained;
    }
}

/* `found_tracks` is the already-located "captionTracks" value, or NULL to
   search `json` for it. */
static void youtube_parse_caption_tracks(
    const char *json, size_t length, const YoutubeJson *found_tracks,
    const YoutubeTrackPreferences *preferences, YoutubeStream *stream,
    YoutubeCaptionCatalog *catalog)
{
    YoutubeJson array;
    if (found_tracks != NULL) array = *found_tracks;
    if (stream == NULL
        || (found_tracks == NULL
            && !youtube_find_key(json, length, "captionTracks", &array)))
        return;
    json_scan_space(&array);
    if (array.at >= array.end || *array.at++ != '[') return;
    const char *preferred = preferences == NULL
        ? NULL : preferences->caption_language;
    if (preferences != NULL && preferences->caption_same_as_audio
        && stream->selected_audio_track >= 0
        && (size_t) stream->selected_audio_track
               < stream->audio_track_count) {
        preferred = stream->audio_tracks[
            (size_t) stream->selected_audio_track].language;
    }
    /* The player response itself has a strict byte/span ceiling. Continue to
       its array end so a preferred late track cannot be hidden by the six-row
       presentation bound; retained state remains fixed at six entries. */
    while (array.at < array.end) {
        json_scan_space(&array);
        if (array.at < array.end && *array.at == ']') break;
        const char *object = NULL;
        size_t object_length = 0;
        YoutubeJson value;
        if (!youtube_object_span(array, &object, &object_length)) break;
        YoutubeJson after = array;
        if (!json_skip_value(&after, 1)) break;
        MediaTrack track = {0};
        char base_url[MEDIA_CAPTION_URL_CAPACITY] = {0};
        if (youtube_find_key(object, object_length, "baseUrl", &value))
            (void) json_scan_string(&value, base_url, sizeof(base_url));
        if (youtube_find_key(object, object_length, "languageCode", &value))
            (void) json_scan_string(
                &value, track.language, sizeof(track.language));
        if (youtube_find_key(object, object_length, "vssId", &value))
            (void) json_scan_string(&value, track.id, sizeof(track.id));
        if (youtube_find_key(object, object_length, "name", &value))
            youtube_caption_label(value, track.label);
        char kind[16] = {0};
        if (youtube_find_key(object, object_length, "kind", &value))
            (void) json_scan_string(&value, kind, sizeof(kind));
        track.automatic = strcmp(kind, "asr") == 0;
        if (track.id[0] == '\0')
            snprintf(track.id, sizeof(track.id), "%s", track.language);
        youtube_track_apply_friendly_language_label(&track, "Subtitles");
        if (track.id[0] != '\0' && base_url[0] != '\0'
            && youtube_caption_url_supported(base_url)) {
            char vtt_url[MEDIA_CAPTION_URL_CAPACITY] = {0};
            int written = snprintf(
                vtt_url, sizeof(vtt_url), "%s%sfmt=vtt", base_url,
                strchr(base_url, '?') == NULL ? "?" : "&");
            if (written <= 0 || (size_t) written >= sizeof(vtt_url)) {
                array = after;
                json_scan_space(&array);
                if (array.at < array.end && *array.at == ',') array.at++;
                else if (array.at >= array.end || *array.at != ']') break;
                continue;
            }
            if (preferences != NULL
                && preferences->caption_track_id[0] != '\0'
                && strcmp(track.id,
                          preferences->caption_track_id) == 0) {
                snprintf(stream->captions.url,
                         sizeof(stream->captions.url), "%s", vtt_url);
            }
            youtube_retain_caption_track(
                stream, &track, vtt_url, catalog, preferences, preferred);
        }
        array = after;
        json_scan_space(&array);
        if (array.at < array.end && *array.at == ',') array.at++;
        else if (array.at >= array.end || *array.at != ']') break;
    }
    stream->captions.selected = -1;
    if (preferences != NULL && preferences->caption_track_id[0] != '\0') {
        for (size_t at = 0; at < stream->captions.count; at++) {
            if (strcmp(stream->captions.tracks[at].id,
                       preferences->caption_track_id) == 0) {
                stream->captions.selected = (int8_t) at;
                break;
            }
        }
    }
}

static bool youtube_use_live_hls(YoutubeJson value, YoutubeStream *parsed,
                                 YoutubeStream *stream, char *error,
                                 size_t error_size)
{
    if (!json_scan_string(
            &value, parsed->media_url, sizeof(parsed->media_url))
        || !youtube_media_url_supported(parsed->media_url)) {
        youtube_error(error, error_size,
                      "format: untrusted live HLS manifest");
        return false;
    }
    snprintf(parsed->mime_type, sizeof(parsed->mime_type), "%s",
             "application/vnd.apple.mpegurl");
    parsed->live_hls = true;
    *stream = *parsed;
    return true;
}

const char *youtube_playability_name(YoutubePlayability playability)
{
    switch (playability) {
    case YOUTUBE_PLAYABILITY_OK: return "ok";
    case YOUTUBE_PLAYABILITY_LOGIN_REQUIRED: return "login-required";
    case YOUTUBE_PLAYABILITY_AGE_RESTRICTED: return "age-restricted";
    case YOUTUBE_PLAYABILITY_REGION_BLOCKED: return "region-blocked";
    case YOUTUBE_PLAYABILITY_LIVE_UNSUPPORTED: return "live-unsupported";
    case YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED:
        return "upcoming";
    case YOUTUBE_PLAYABILITY_UNAVAILABLE: return "unavailable";
    case YOUTUBE_PLAYABILITY_CLIENT_REJECTED: return "client-rejected";
    case YOUTUBE_PLAYABILITY_DRM_PROTECTED: return "drm-protected";
    case YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED: return "payment-required";
    case YOUTUBE_PLAYABILITY_UNKNOWN:
    default:
        return "unknown";
    }
}

bool youtube_playability_is_globally_terminal(
    YoutubePlayability playability)
{
    return playability == YOUTUBE_PLAYABILITY_REGION_BLOCKED
        || playability == YOUTUBE_PLAYABILITY_LIVE_UNSUPPORTED
        || playability == YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED;
}

/* A verdict that tells the user what is wrong better than a later client's
   refusal does, so the first one seen is kept for the final error. */
static bool youtube_playability_actionable(YoutubePlayability playability)
{
    return playability == YOUTUBE_PLAYABILITY_AGE_RESTRICTED
        || playability == YOUTUBE_PLAYABILITY_DRM_PROTECTED
        || playability == YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED;
}

/* Whether the kept verdict replaces the final client's. A refusal or an
   unknown failure says less than either; a protected video also explains
   a final client whose response held no usable format (verdict OK). */
static bool youtube_actionable_explains(
    YoutubePlayability actionable, YoutubePlayability final_verdict)
{
    return final_verdict == YOUTUBE_PLAYABILITY_UNKNOWN
        || final_verdict == YOUTUBE_PLAYABILITY_LOGIN_REQUIRED
        || final_verdict == YOUTUBE_PLAYABILITY_UNAVAILABLE
        || final_verdict == YOUTUBE_PLAYABILITY_CLIENT_REJECTED
        || (final_verdict == YOUTUBE_PLAYABILITY_OK
            && actionable == YOUTUBE_PLAYABILITY_DRM_PROTECTED);
}

bool youtube_media_url_supported(const char *url)
{
    TilefinchUrl media_url;
    if (!tilefinch_url_parse(url, &media_url)
        || media_url.scheme != TILEFINCH_URL_SCHEME_HTTPS
        || media_url.port != 443
        || media_url.has_fragment
        || media_url.ipv6_literal
        || media_url.host_length < strlen("googlevideo.com")) {
        return false;
    }
    const char *media_host =
        media_url.value + media_url.host_offset;
    const char *media_suffix =
        media_host + media_url.host_length - strlen("googlevideo.com");
    return strncasecmp(
               media_suffix, "googlevideo.com",
               strlen("googlevideo.com")) == 0
        && (media_suffix == media_host || media_suffix[-1] == '.');
}

static uint64_t youtube_url_expiry(const char *url)
{
    if (url == NULL) return 0;
    const char *query = strchr(url, '?');
    if (query == NULL) return 0;
    query++;
    while (*query != '\0' && *query != '#') {
        const char *end = query;
        while (*end != '\0' && *end != '&' && *end != '#') end++;
        static const char prefix[] = "expire=";
        if ((size_t) (end - query) > sizeof(prefix) - 1u
            && memcmp(query, prefix, sizeof(prefix) - 1u) == 0) {
            uint64_t value = 0;
            const char *digit = query + sizeof(prefix) - 1u;
            if (digit == end) return 0;
            while (digit < end) {
                if (!isdigit((unsigned char) *digit)
                    || value > (UINT64_MAX
                                - (uint64_t) (*digit - '0')) / 10u) {
                    return 0;
                }
                value = value * 10u + (uint64_t) (*digit - '0');
                digit++;
            }
            return value;
        }
        query = *end == '&' ? end + 1 : end;
    }
    return 0;
}

/* A response whose inventory names DRM: the IOS client's movies carry
   drmParams and a FairPlay-only HLS manifest, the web clients' formats
   carry drmFamilies, and licenseInfos names the license servers. A
   response without one usable stream and with any of these is a protected
   video, not a format gap. Not globally terminal: another client may still
   be offered clear formats (some sessions get DRM on every TV video). */
static bool youtube_fail_if_drm(
    const char *streaming_json, size_t streaming_length,
    YoutubePlayability *playability, char *error, size_t error_size)
{
    static const char *const keys[] = {
        "drmParams", "drmFamilies", "licenseInfos"
    };
    YoutubeJson values[3];
    bool found[3];
    youtube_find_plain_keys(
        streaming_json, streaming_length, keys, 3, values, found);
    if (!found[0] && !found[1] && !found[2]) return false;
    if (playability != NULL) *playability = YOUTUBE_PLAYABILITY_DRM_PROTECTED;
    youtube_error(
        error, error_size,
        "playability: drm-protected: OK (offers only DRM-protected streams)");
    return true;
}

static bool youtube_parse_player_response_diagnostic_with_scratch(
    const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubePlayability *playability,
    const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, YoutubeCaptionCatalog *caption_catalog,
    YoutubePlayerParseScratch *scratch,
    char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (playability != NULL) *playability = YOUTUBE_PLAYABILITY_UNKNOWN;
    if (json == NULL || length == 0 || stream == NULL || scratch == NULL
        || maximum_height <= 0 || length > YOUTUBE_PLAYER_MAXIMUM_BYTES) {
        youtube_error(error, error_size, "invalid bounded player response");
        return false;
    }
    memset(scratch, 0, sizeof(*scratch));
    if (caption_catalog != NULL)
        memset(caption_catalog, 0, sizeof(*caption_catalog));
    YoutubeStream *parsed = &scratch->parsed;
    parsed->selected_audio_track = -1;
    parsed->captions.selected = -1;
    if (video_id != NULL) {
        snprintf(parsed->video_id, sizeof(parsed->video_id), "%s", video_id);
    }
    YoutubeJson value;
    const char *playability_json = NULL;
    size_t playability_length = 0;
    char status[64] = {0};
    /* The response-wide keys, located in one pass over up to 2 MiB. */
    static const char *const top_keys[] = {
        "playabilityStatus", "videoDetails", "streamingData", "captionTracks"
    };
    enum { TOP_PLAYABILITY, TOP_DETAILS, TOP_STREAMING, TOP_CAPTIONS };
    YoutubeJson top_values[4];
    bool top_found[4];
    youtube_find_plain_keys(json, length, top_keys, 4, top_values,
                            top_found);
    const YoutubeJson *caption_tracks = top_found[TOP_CAPTIONS]
        ? &top_values[TOP_CAPTIONS] : NULL;
    if (top_found[TOP_PLAYABILITY]) value = top_values[TOP_PLAYABILITY];
    if (!top_found[TOP_PLAYABILITY]
        || !youtube_object_span(
            value, &playability_json, &playability_length)
        || !youtube_find_key(
            playability_json, playability_length, "status", &value)
        || !json_scan_string(&value, status, sizeof(status))) {
        youtube_error(
            error, error_size,
            "malformed YouTube playability status");
        return false;
    }
    if (status[0] != '\0' && strcmp(status, "OK") != 0) {
        char reason[192] = {0};
        if (youtube_find_key(
                playability_json, playability_length, "reason", &value)) {
            (void) json_scan_string(&value, reason, sizeof(reason));
        }
        YoutubePlayability classified =
            YOUTUBE_PLAYABILITY_CLIENT_REJECTED;
        /* The reason is display text, so only whole phrases classify it
           ("age" alone matched "Management" and "page"). The age phrases
           are the gate texts YouTube sends: "Sign in to confirm your age",
           the embedded "may be inappropriate for some users" and
           "age-restricted"; the two statuses are its age-check states. An
           upcoming event is classified from structure only: an ended
           Premiere's reason also names "premiere". */
        bool upcoming = strcmp(status, "LIVE_STREAM_OFFLINE") == 0
            || youtube_find_key(
                   playability_json, playability_length, "offlineSlate",
                   &value);
        /* The reason arrives in the requested language, so structure is
           checked as well: an age gate names its legacy gate reason, and
           a paid title's error screen carries a paid-content (YPC) trailer
           renderer. Region and private refusals have no such marker and
           are still read from English phrases. */
        bool age_gate = youtube_find_key(
            playability_json, playability_length,
            "desktopLegacyAgeGateReason", &value);
        bool paid_content = youtube_find_key(
                playability_json, playability_length,
                "playerLegacyDesktopYpcTrailerRenderer", &value)
            || youtube_find_key(
                playability_json, playability_length,
                "ypcTrailerRenderer", &value);
        if (age_gate
            || youtube_ascii_contains(reason, "confirm your age")
            || youtube_ascii_contains(reason, "age-restricted")
            || youtube_ascii_contains(reason, "age restricted")
            || youtube_ascii_contains(
                   reason, "inappropriate for some users")
            || strcmp(status, "AGE_CHECK_REQUIRED") == 0
            || strcmp(status, "AGE_VERIFICATION_REQUIRED") == 0) {
            classified = YOUTUBE_PLAYABILITY_AGE_RESTRICTED;
        } else if (youtube_ascii_contains(reason, "country")
                   || youtube_ascii_contains(reason, "region")) {
            classified = YOUTUBE_PLAYABILITY_REGION_BLOCKED;
        } else if (paid_content
                   || youtube_ascii_contains(reason, "requires payment")) {
            classified = YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED;
        } else if (strcmp(status, "LOGIN_REQUIRED") == 0) {
            classified = YOUTUBE_PLAYABILITY_LOGIN_REQUIRED;
        } else if (upcoming) {
            classified = YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED;
        } else if (youtube_ascii_contains(reason, "unavailable")
                   || youtube_ascii_contains(reason, "private")
                   || youtube_ascii_contains(reason, "removed")) {
            classified = YOUTUBE_PLAYABILITY_UNAVAILABLE;
        }
        if (playability != NULL) *playability = classified;
        if (classified == YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED) {
            youtube_error(
                error, error_size,
                "playability: upcoming: Premiere or live stream has not started yet");
            return false;
        }
        youtube_error(
            error, error_size, "playability: %s: %s%s%s",
            youtube_playability_name(classified), status,
            reason[0] == '\0' ? "" : " (",
            reason[0] == '\0' ? "" : reason);
        if (reason[0] != '\0' && error != NULL && error_size != 0) {
            size_t used = strlen(error);
            if (used + 1u < error_size)
                snprintf(error + used, error_size - used, ")");
        }
        return false;
    }
    const char *details_json = NULL;
    size_t details_length = 0;
    if (top_found[TOP_DETAILS]) value = top_values[TOP_DETAILS];
    bool have_details = top_found[TOP_DETAILS]
        && youtube_object_span(value, &details_json, &details_length);
    /*
     * isLiveContent describes provenance and remains true on archived
     * broadcasts. isLive/liveStreamability are active-delivery signals:
     * prefer the rolling HLS window even if the response also exposes a
     * transient MP4 inventory.
     */
    if (playability != NULL) *playability = YOUTUBE_PLAYABILITY_OK;
    if (have_details
        && youtube_find_key(
            details_json, details_length, "title", &value)) {
        (void) json_scan_string(&value, parsed->title, sizeof(parsed->title));
    }
    const char *streaming_json = NULL;
    size_t streaming_length = 0;
    if (top_found[TOP_STREAMING]) value = top_values[TOP_STREAMING];
    if (!top_found[TOP_STREAMING]
        || !youtube_object_span(
            value, &streaming_json, &streaming_length)) {
        youtube_error(error, error_size, "format: no stream inventory");
        return false;
    }
    /* The URLs' lifetime as the server counts it from this response. */
    uint64_t lifetime_seconds = 0;
    if (youtube_find_key(streaming_json, streaming_length,
                         "expiresInSeconds", &value)
        && json_unsigned_value(&value, &lifetime_seconds)
        && lifetime_seconds <= YOUTUBE_LIFETIME_MAXIMUM_SECONDS)
        parsed->lifetime_seconds = lifetime_seconds;
    bool have_hls_manifest = youtube_find_key(
        streaming_json, streaming_length, "hlsManifestUrl", &value);
    YoutubeJson hls_value = value;
    /* Some client profiles omit videoDetails.isLive but expose the active
       contract through liveStreamability. LIVE_STREAM_OFFLINE was rejected
       above, and an offline slate marks a stream that has not started, so
       an upcoming event cannot be mistaken for a playable feed. */
    bool active_live = youtube_find_key(
            playability_json, playability_length, "liveStreamability", &value)
        && !youtube_find_key(
            playability_json, playability_length, "offlineSlate", &value);
    if (have_details
        && youtube_find_key(details_json, details_length, "isLive", &value)) {
        (void) json_boolean_value(&value, &active_live);
    }
    if (active_live && have_hls_manifest) {
        youtube_parse_caption_tracks(
            json, length, caption_tracks, preferences, parsed,
            caption_catalog);
        return youtube_use_live_hls(
            hls_value, parsed, stream, error, error_size);
    }
    YoutubeFormat *selected = &scratch->selected;
    bool have_progressive = youtube_find_key(
        streaming_json, streaming_length, "formats", &value);
    if (have_progressive
        && !youtube_parse_formats(
            &value, maximum_height, false, selected, NULL,
            parsed, preferences)) {
        youtube_error(
            error, error_size,
            "format: malformed YouTube format inventory");
        return false;
    }
    YoutubeFormat *selected_audio = &scratch->selected_audio;
    YoutubeFormat *adaptive_video = &scratch->adaptive_video;
    bool have_adaptive = youtube_find_key(
        streaming_json, streaming_length, "adaptiveFormats", &value);
    if (have_adaptive) {
        if (!youtube_parse_formats(
                &value, maximum_height, true,
                adaptive_video, selected_audio,
                parsed, preferences)) {
            youtube_error(
                error, error_size,
                "format: malformed YouTube adaptive inventory");
            return false;
        }
    }
    /* Only an active live stream opens its HLS manifest. The player's
       provider HLS path is the rolling live source (no timeline, no seeking)
       and an HLS rendition has no content length for the unattested
       delivery cap, so a video that is not live and offers nothing but
       HLS here is a format failure; the client ladder tries the next
       profile. */
    if (!have_progressive && !have_adaptive) {
        if (!youtube_fail_if_drm(
                streaming_json, streaming_length, playability,
                error, error_size))
            youtube_error(error, error_size, "format: no stream inventory");
        return false;
    }
    bool progressive_delivery_is_sized =
        selected->url[0] != '\0' && selected->content_length != 0;
    if (adaptive_video->url[0] != '\0'
        && selected_audio->url[0] != '\0'
        && (!progressive_delivery_is_sized
            || youtube_video_quality(adaptive_video)
                >= youtube_video_quality(selected))) {
        *selected = *adaptive_video;
    } else {
        memset(selected_audio, 0, sizeof(*selected_audio));
    }
    if (selected->url[0] == '\0') {
        if (!youtube_fail_if_drm(
                streaming_json, streaming_length, playability,
                error, error_size))
            youtube_error(
                error, error_size,
                "format: no unciphered AVC video and AAC audio within %dp",
                maximum_height);
        return false;
    }
    if (!youtube_media_url_supported(selected->url)
        || (selected_audio->url[0] != '\0'
            && !youtube_media_url_supported(selected_audio->url))) {
        youtube_error(
            error, error_size,
            "format: YouTube returned an untrusted media host");
        return false;
    }
    parsed->itag = selected->itag;
    parsed->width = selected->width;
    parsed->height = selected->height;
    parsed->duration_ms = selected->duration_ms;
    parsed->content_length = selected->content_length;
    parsed->bitrate = selected->bitrate;
    snprintf(
        parsed->media_url, sizeof(parsed->media_url), "%s", selected->url);
    snprintf(
        parsed->mime_type, sizeof(parsed->mime_type), "%s", selected->mime);
    if (selected_audio->url[0] != '\0') {
        youtube_add_audio_track(
            parsed, &selected_audio->audio_track, preferences);
        parsed->split_streams = true;
        parsed->audio_itag = selected_audio->itag;
        parsed->audio_content_length = selected_audio->content_length;
        parsed->audio_bitrate = selected_audio->bitrate;
        if (selected_audio->duration_ms > parsed->duration_ms)
            parsed->duration_ms = selected_audio->duration_ms;
        snprintf(
            parsed->audio_url, sizeof(parsed->audio_url), "%s",
            selected_audio->url);
        snprintf(
            parsed->audio_mime_type, sizeof(parsed->audio_mime_type), "%s",
            selected_audio->mime);
        for (size_t at = 0; at < parsed->audio_track_count; at++) {
            if (strcmp(parsed->audio_tracks[at].id,
                       selected_audio->audio_track.id) == 0) {
                parsed->selected_audio_track = (int8_t) at;
                break;
            }
        }
    }
    youtube_parse_caption_tracks(
        json, length, caption_tracks, preferences, parsed, caption_catalog);
    *stream = *parsed;
    return true;
}

bool youtube_parse_player_response_diagnostic(
    const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubePlayability *playability,
    YoutubeStream *stream,
    char *error, size_t error_size)
{
    YoutubePlayerParseScratch scratch;
    return youtube_parse_player_response_diagnostic_with_scratch(
        json, length, video_id, maximum_height, playability,
        NULL, stream, NULL, &scratch, error, error_size);
}

bool youtube_parse_player_response_with_preferences(
    const char *json, size_t length, const char *video_id,
    int maximum_height, const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, char *error, size_t error_size)
{
    YoutubePlayerParseScratch scratch;
    return youtube_parse_player_response_diagnostic_with_scratch(
        json, length, video_id, maximum_height, NULL,
        preferences, stream, NULL, &scratch, error, error_size);
}

bool youtube_parse_player_response_with_preferences_and_caption_catalog(
    const char *json, size_t length, const char *video_id,
    int maximum_height, const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, YoutubeCaptionCatalog *catalog,
    char *error, size_t error_size)
{
    YoutubePlayerParseScratch scratch;
    return youtube_parse_player_response_diagnostic_with_scratch(
        json, length, video_id, maximum_height, NULL,
        preferences, stream, catalog, &scratch, error, error_size);
}

static bool youtube_parse_player_response_diagnostic_budget(
    Budget *budget, const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubePlayability *playability,
    const YoutubeTrackPreferences *preferences,
    YoutubeStream *stream, YoutubeCaptionCatalog *caption_catalog,
    char *error, size_t error_size)
{
    YoutubePlayerParseScratch *scratch = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*scratch));
    if (scratch == NULL) {
        youtube_error(error, error_size, "player: parse admission failed");
        return false;
    }
    bool parsed = youtube_parse_player_response_diagnostic_with_scratch(
        json, length, video_id, maximum_height, playability,
        preferences, stream, caption_catalog, scratch, error, error_size);
    budget_free(budget, scratch);
    return parsed;
}

bool youtube_parse_player_response(
    const char *json, size_t length, const char *video_id,
    int maximum_height, YoutubeStream *stream,
    char *error, size_t error_size)
{
    return youtube_parse_player_response_diagnostic(
        json, length, video_id, maximum_height, NULL,
        stream, error, error_size);
}

bool youtube_watch_url_video_id(
    const char *watch_url, char output[YOUTUBE_VIDEO_ID_CAPACITY])
{
    if (watch_url == NULL || output == NULL) return false;
    TilefinchUrl url;
    if (!tilefinch_url_parse(watch_url, &url)
        || url.scheme != TILEFINCH_URL_SCHEME_HTTPS) return false;
    const char *start = NULL;
    const char *end = NULL;
    if (youtube_host_is(&url, "youtu.be")) {
        start = url.value + url.path_offset;
        end = start + url.path_length;
        while (start < end && *start == '/') start++;
    } else if (youtube_host_is(&url, "youtube.com")
               || youtube_host_is(&url, "www.youtube.com")
               || youtube_host_is(&url, "m.youtube.com")) {
        const char *path = url.value + url.path_offset;
        if (url.path_length > 8u && memcmp(path, "/shorts/", 8u) == 0) {
            start = path + 8u;
            end = path + url.path_length;
        } else if ((url.path_length == 6u
                    || (url.path_length == 7u && path[6] == '/'))
                   && memcmp(path, "/watch", 6u) == 0) {
            if (!url.has_query) return false;
            const char *query = url.value + url.query_offset;
            const char *query_end = query + url.query_length;
            YoutubeQueryField field;
            while (youtube_query_next(&query, query_end, &field)) {
                if (youtube_query_field_is(&field, "v")
                    && field.value_end > field.value) {
                    start = field.value;
                    end = field.value_end;
                    break;
                }
            }
        } else {
            return false;
        }
    }
    if (start == NULL || end == NULL || start == end
        || (size_t) (end - start) >= YOUTUBE_VIDEO_ID_CAPACITY) return false;
    size_t length = (size_t) (end - start);
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) start[i];
        if (!isalnum(byte) && byte != '-' && byte != '_') return false;
    }
    memcpy(output, start, length);
    output[length] = '\0';
    return true;
}

static bool watch_route_id(const char *url, char video_id[YOUTUBE_VIDEO_ID_CAPACITY])
{
    if (!youtube_watch_url_video_id(url, video_id)) return false;
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed) || !parsed.has_query) return true;
    const char *at = parsed.value + parsed.query_offset;
    const char *end = at + parsed.query_length;
    YoutubeQueryField field;
    while (youtube_query_next(&at, end, &field)) {
        if (youtube_query_field_is(&field, "tilefinch_view")
            && field.value_end > field.value) return false;
    }
    return true;
}

bool youtube_watch_url_supported(const char *url)
{
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    return watch_route_id(url, id);
}

bool youtube_watch_url_matches_id(const char *url, const char *requested)
{
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (requested == NULL || !watch_route_id(url, id)) return false;
    size_t length = strcspn(requested, "&#");
    return strlen(id) == length && memcmp(id, requested, length) == 0;
}

/* Units in h, m, s order and each at most once. Every number is at most six
   digits, so the sum cannot overflow before the one-week ceiling. */
bool youtube_start_seconds_parse(const char *value, const char *end,
                                 unsigned *seconds)
{
    static const char units[] = "hms";
    static const uint32_t unit_seconds[] = {3600u, 60u, 1u};
    uint64_t total = 0;
    size_t next_unit = 0;
    if (value == NULL || end <= value || end - value > 24) return false;
    for (const char *at = value; at < end;) {
        const char *digits = at;
        uint64_t number = 0;
        while (at < end && at - digits < 6 && *at >= '0' && *at <= '9')
            number = number * 10u + (unsigned) (*at++ - '0');
        if (at == digits) return false;
        if (at == end) {
            /* A unitless number is the whole value or nothing. */
            if (digits != value) return false;
            total = number;
            break;
        }
        size_t unit = next_unit;
        while (unit < sizeof(unit_seconds) / sizeof(unit_seconds[0])
               && units[unit] != *at) unit++;
        if (unit == sizeof(unit_seconds) / sizeof(unit_seconds[0]))
            return false;
        total += number * unit_seconds[unit];
        next_unit = unit + 1u;
        at++;
    }
    if (total > YOUTUBE_START_MAXIMUM_SECONDS) return false;
    *seconds = (unsigned) total;
    return true;
}

/* The first non-empty t= or start= field in one '&'-separated component
   decides; a malformed one reads as zero. */
static bool youtube_start_field_us(const char *at, const char *end,
                                   uint64_t *start_us)
{
    YoutubeQueryField field;
    for (unsigned fields = 0;
         fields < 128u && youtube_query_next(&at, end, &field); fields++) {
        if ((youtube_query_field_is(&field, "t")
             || youtube_query_field_is(&field, "start"))
            && field.value_end > field.value) {
            unsigned seconds = 0;
            *start_us = youtube_start_seconds_parse(
                    field.value, field.value_end, &seconds)
                ? seconds * UINT64_C(1000000) : 0;
            return true;
        }
    }
    return false;
}

uint64_t youtube_watch_url_start_time_us(const char *source)
{
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    TilefinchUrl url;
    if (!youtube_watch_url_video_id(source, id)
        || !tilefinch_url_parse(source, &url)) return 0;
    uint64_t start_us = 0;
    if (url.has_query
        && youtube_start_field_us(url.value + url.query_offset,
               url.value + url.query_offset + url.query_length, &start_us))
        return start_us;
    /* The older share form carries the time in the fragment (#t=1m30s). */
    if (url.has_fragment)
        (void) youtube_start_field_us(url.value + url.fragment_offset,
            url.value + url.fragment_offset + url.fragment_length, &start_us);
    return start_us;
}

static bool youtube_watch_string(const char *html, size_t length,
                                 const char *key, char *output,
                                 size_t output_size)
{
    YoutubeJson value;
    return youtube_find_key(html, length, key, &value)
        && json_scan_string(&value, output, output_size);
}

/* The watch page arrives in chunks, so a number at the end of the received
   prefix may be cut short ("STS":2012 of 20125). Only a number followed by
   its JSON terminator is complete. */
static bool youtube_watch_unsigned(const char *html, size_t length,
                                   const char *key, uint64_t *output)
{
    YoutubeJson value;
    uint64_t number = 0;
    if (!youtube_find_key(html, length, key, &value)
        || !json_unsigned_value(&value, &number)) return false;
    json_scan_space(&value);
    if (value.at >= value.end || *value.at == '\0'
        || strchr(",}]", *value.at) == NULL) return false;
    *output = number;
    return true;
}

static bool youtube_json_escape(char *output, size_t output_size,
                                const char *value)
{
    if (output == NULL || output_size < 3u || value == NULL) return false;
    size_t used = 0;
    output[used++] = '"';
    for (const unsigned char *at = (const unsigned char *) value;
         *at != '\0'; at++) {
        const char *escape = NULL;
        if (*at == '"') escape = "\\\"";
        else if (*at == '\\') escape = "\\\\";
        if (escape != NULL) {
            if (used + 2u >= output_size) return false;
            output[used++] = escape[0];
            output[used++] = escape[1];
        } else {
            if (*at < 0x20u || used + 1u >= output_size) return false;
            output[used++] = (char) *at;
        }
    }
    if (used + 1u >= output_size) return false;
    output[used++] = '"';
    output[used] = '\0';
    return true;
}

static void youtube_accept_response_cookies(
    BrowserSession *session, const TilefinchRequestContext *request_context,
    const FetchResult *fetch, const char *fallback_url)
{
    for (size_t i = 0; i < fetch->set_cookie_count; i++) {
        TilefinchRequestContext response_context = *request_context;
        response_context.target_url = fetch_set_cookie_url(
            fetch, i, fallback_url);
        (void) browser_session_cookie_set_http_context(
            session, &response_context, fetch->set_cookies[i]);
    }
}

static long youtube_remaining_timeout_ms(uint64_t deadline_ns)
{
    uint64_t now = tilefinch_platform_monotonic_time_ns();
    if (now >= deadline_ns) return 0;
    uint64_t remaining_ms = (deadline_ns - now + UINT64_C(999999))
                          / UINT64_C(1000000);
    return remaining_ms > (uint64_t) LONG_MAX
        ? LONG_MAX : (long) remaining_ms;
}

typedef struct {
    char visitor_json[2048];
    char visitor_field[2112];
    char playback_context[384];
    char body[8192];
    char url[512];
    char extra_headers[1536];
    char cookies[BROWSER_COOKIE_HEADER_CAPACITY];
    TilefinchRequestContext context;
    FetchRequest request;
} YoutubePreparedPlayerRequest;

static bool youtube_resolver_url_supported(const char *value)
{
    TilefinchUrl url;
    return value != NULL && tilefinch_url_parse(value, &url)
        && url.scheme == TILEFINCH_URL_SCHEME_HTTPS
        && (youtube_host_is(&url, "youtube.com")
            || youtube_host_is(&url, "www.youtube.com")
            || youtube_host_is(&url, "m.youtube.com"));
}

static bool youtube_prepare_player_request(
    BrowserSession *session, const YoutubeClientProfile *profile,
    const char *canonical_watch, const char *video_id,
    const char *api_key, const char *visitor,
    uint64_t signature_timestamp, const char *language,
    YoutubePreparedPlayerRequest *prepared,
    char *error, size_t error_size)
{
    if (session == NULL || profile == NULL || canonical_watch == NULL
        || video_id == NULL || prepared == NULL
        || !youtube_language_tag_safe(language)) return false;
    memset(prepared, 0, sizeof(*prepared));
    if (visitor != NULL && visitor[0] != '\0') {
        if (!youtube_header_value_safe(visitor)
            || !youtube_json_escape(
                prepared->visitor_json, sizeof(prepared->visitor_json),
                visitor)) {
            youtube_error(error, error_size,
                          "player: visitor identifier exceeded bound");
            return false;
        }
        int length = snprintf(
            prepared->visitor_field, sizeof(prepared->visitor_field),
            ",\"visitorData\":%s", prepared->visitor_json);
        if (length < 0
            || (size_t) length >= sizeof(prepared->visitor_field)) {
            youtube_error(error, error_size,
                          "player: visitor identifier exceeded bound");
            return false;
        }
    }
    if (signature_timestamp != 0) {
        int length = snprintf(
            prepared->playback_context,
            sizeof(prepared->playback_context),
            ",\"playbackContext\":{\"contentPlaybackContext\":{"
            "\"html5Preference\":\"HTML5_PREF_WANTS\","
            "\"signatureTimestamp\":%llu}}",
            (unsigned long long) signature_timestamp);
        if (length < 0
            || (size_t) length >= sizeof(prepared->playback_context)) {
            youtube_error(error, error_size,
                          "player: playback context exceeded bound");
            return false;
        }
    }
    int body_length = snprintf(
        prepared->body, sizeof(prepared->body),
        "{\"context\":{\"client\":{\"clientName\":\"%s\","
        "\"clientVersion\":\"%s\",%s,\"hl\":\"%s\","
        "\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0%s}%s},"
        "\"videoId\":\"%s\"%s,"
        "\"contentCheckOk\":true,\"racyCheckOk\":true}",
        profile->name, profile->version, profile->context_fields, language,
        prepared->visitor_field, profile->context_extra,
        video_id, prepared->playback_context);
    int url_length = api_key == NULL || api_key[0] == '\0'
        ? snprintf(
            prepared->url, sizeof(prepared->url),
            "https://www.youtube.com/youtubei/v1/player?prettyPrint=false")
        : snprintf(
            prepared->url, sizeof(prepared->url),
            "https://www.youtube.com/youtubei/v1/player?"
            "key=%s&prettyPrint=false", api_key);
    int extra_length = visitor == NULL || visitor[0] == '\0'
        ? snprintf(
            prepared->extra_headers, sizeof(prepared->extra_headers),
            "X-YouTube-Client-Name: %s\n"
            "X-YouTube-Client-Version: %s",
            profile->header_id, profile->version)
        : snprintf(
            prepared->extra_headers, sizeof(prepared->extra_headers),
            "X-YouTube-Client-Name: %s\n"
            "X-YouTube-Client-Version: %s\n"
            "X-Goog-Visitor-Id: %s",
            profile->header_id, profile->version, visitor);
    if (body_length < 0 || (size_t) body_length >= sizeof(prepared->body)
        || url_length < 0 || (size_t) url_length >= sizeof(prepared->url)
        || extra_length < 0
        || (size_t) extra_length >= sizeof(prepared->extra_headers)) {
        youtube_error(error, error_size, "player: request exceeded bound");
        return false;
    }
    prepared->context = (TilefinchRequestContext) {
        .target_url = prepared->url,
        .initiator_url = canonical_watch,
        .top_level_url = canonical_watch,
        .method = "POST",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    (void) browser_session_cookie_header_context(
        session, &prepared->context, prepared->cookies,
        sizeof(prepared->cookies));
    prepared->request = (FetchRequest) {
        .method = "POST",
        .body = prepared->body,
        .body_length = (size_t) body_length,
        .content_type = "application/json",
        .extra_headers = prepared->extra_headers,
        .cookie = prepared->cookies,
        .allow_http_errors = true,
        .referer = canonical_watch,
        .origin = "https://www.youtube.com",
        .accept = "*/*",
        .sec_fetch_dest = "empty",
        .sec_fetch_mode = "same-origin",
        .sec_fetch_site = "same-origin",
        .user_agent = profile->user_agent,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = canonical_watch,
        .initiator_url = canonical_watch,
        .referrer_source = canonical_watch,
        .connect_timeout_ms = YOUTUBE_RESOLVER_CONNECT_TIMEOUT_MS,
        .redirect_same_origin_only = true,
        .redirect_url_validator = youtube_resolver_url_supported,
        .cookie_session = session,
        .cookie_context = &prepared->context
    };
    return true;
}

static bool youtube_fetch_player_profile(
    Budget *budget, BrowserSession *session,
    const YoutubeClientProfile *profile,
    const char *canonical_watch, const char *video_id,
    const char *api_key, const char *visitor,
    uint64_t signature_timestamp, const char *language, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque,
    FetchResult *player, char *error, size_t error_size)
{
    if (budget == NULL || session == NULL || profile == NULL
        || canonical_watch == NULL || video_id == NULL || player == NULL
        || timeout_ms <= 0) {
        youtube_error(error, error_size, "player: invalid request");
        return false;
    }
    YoutubePreparedPlayerRequest *prepared = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*prepared));
    if (prepared == NULL) {
        youtube_error(error, error_size, "player: request admission failed");
        return false;
    }
    if (!youtube_prepare_player_request(
        session, profile, canonical_watch, video_id,
            api_key, visitor, signature_timestamp, language, prepared,
            error, error_size)) {
        budget_free(budget, prepared);
        return false;
    }
    bool ok = fetch_request_cancelable(
        budget, prepared->url, &prepared->request,
        YOUTUBE_PLAYER_MAXIMUM_BYTES, timeout_ms,
        cancel, cancel_opaque, player);
    if (!ok) {
        youtube_error(
            error, error_size, "player: fetch failed: %s",
            player->error[0] == '\0'
                ? "transport failure" : player->error);
        budget_free(budget, prepared);
        return false;
    }
    youtube_accept_response_cookies(
        session, &prepared->context, player, prepared->url);
    budget_free(budget, prepared);
    return true;
}

static bool youtube_finish_resolved_stream(
    YoutubeStream *resolved, const YoutubeClientProfile *profile,
    unsigned attempts, size_t player_bytes, long player_status,
    size_t watch_bytes, long watch_status,
    YoutubeStream *stream, char *error, size_t error_size)
{
    /* How long the URLs serve from now. The response states it
       (expiresInSeconds), so it is counted on the monotonic clock: the
       URLs' expire= is server time, and comparing it with a PSP clock set
       ahead (a wrong time zone is enough) rejected every fresh URL. Only a
       response without a stated lifetime falls back to that comparison. */
    uint64_t lifetime = resolved->lifetime_seconds;
    if (lifetime == 0) {
        uint64_t video_expiry = youtube_url_expiry(resolved->media_url);
        uint64_t audio_expiry = resolved->split_streams
            ? youtube_url_expiry(resolved->audio_url) : video_expiry;
        uint64_t expiry = video_expiry;
        if (expiry == 0 || (audio_expiry != 0 && audio_expiry < expiry))
            expiry = audio_expiry;
        uint64_t wall = tilefinch_platform_wall_time_ns()
                      / UINT64_C(1000000000);
        lifetime = expiry == 0 ? 0 : expiry > wall ? expiry - wall : 1u;
    }
    if (lifetime != 0 && lifetime <= YOUTUBE_EXPIRY_MARGIN_SECONDS) {
        youtube_error(
            error, error_size,
            "format: media URL expires too soon");
        return false;
    }
    uint64_t now = tilefinch_platform_monotonic_time_ns()
                 / UINT64_C(1000000000);
    resolved->expires_monotonic_s = lifetime == 0 ? 0
        : lifetime > UINT64_MAX - now ? UINT64_MAX : now + lifetime;
    resolved->client_attempts = attempts;
    snprintf(
        resolved->client_name, sizeof(resolved->client_name),
        "%s", profile->name);
    resolved->player_bytes = player_bytes;
    resolved->player_status = player_status;
    resolved->watch_bytes = watch_bytes;
    resolved->watch_status = watch_status;
    *stream = *resolved;
    return true;
}

/* A direct (unenriched) player response becomes the stream only when its
   client may deliver it directly and its URLs outlive the expiry margin.
   The error names whichever check failed: an admitted stream whose URLs
   expire too soon must not report that it needs enrichment. */
static bool youtube_accept_direct_stream(
    YoutubeStream *resolved, const YoutubeClientProfile *profile,
    unsigned attempts, size_t player_bytes, long player_status,
    YoutubeStream *stream, char *error, size_t error_size)
{
    if (!youtube_direct_delivery_admitted(profile->name, resolved)) {
        youtube_error(
            error, error_size,
            "player: %s direct delivery requires enriched context",
            profile->name);
        return false;
    }
    return youtube_finish_resolved_stream(
        resolved, profile, attempts, player_bytes, player_status, 0, 0,
        stream, error, error_size);
}

typedef enum {
    YOUTUBE_RESOLVE_PHASE_DIRECT_START = 0,
    YOUTUBE_RESOLVE_PHASE_DIRECT_WAIT,
    YOUTUBE_RESOLVE_PHASE_DIRECT_PARSE,
    YOUTUBE_RESOLVE_PHASE_WATCH_START,
    YOUTUBE_RESOLVE_PHASE_WATCH_WAIT,
    YOUTUBE_RESOLVE_PHASE_WATCH_PARSE,
    YOUTUBE_RESOLVE_PHASE_ENRICHED_START,
    YOUTUBE_RESOLVE_PHASE_ENRICHED_WAIT,
    YOUTUBE_RESOLVE_PHASE_ENRICHED_PARSE,
    YOUTUBE_RESOLVE_PHASE_COMPLETE,
    YOUTUBE_RESOLVE_PHASE_FAILED
} YoutubeResolvePhase;

static const char *youtube_resolve_phase_name(YoutubeResolvePhase phase)
{
    switch (phase) {
    case YOUTUBE_RESOLVE_PHASE_DIRECT_START: return "direct-start";
    case YOUTUBE_RESOLVE_PHASE_DIRECT_WAIT: return "direct-wait";
    case YOUTUBE_RESOLVE_PHASE_DIRECT_PARSE: return "direct-parse";
    case YOUTUBE_RESOLVE_PHASE_WATCH_START: return "watch-start";
    case YOUTUBE_RESOLVE_PHASE_WATCH_WAIT: return "watch-wait";
    case YOUTUBE_RESOLVE_PHASE_WATCH_PARSE: return "watch-parse";
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_START: return "enriched-start";
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_WAIT: return "enriched-wait";
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_PARSE: return "enriched-parse";
    case YOUTUBE_RESOLVE_PHASE_COMPLETE: return "complete";
    case YOUTUBE_RESOLVE_PHASE_FAILED: return "failed";
    default: return "unknown";
    }
}

struct YoutubeResolveJob {
    Budget *budget;
    BrowserSession *session;
    YoutubeResolverCancelCallback cancel;
    void *cancel_opaque;
    int maximum_height;
    size_t watch_maximum_bytes;
    size_t player_maximum_bytes;
    uint64_t deadline_ns;
    YoutubeResolvePhase phase;
    size_t client_index;
    unsigned attempts;
    size_t total_player_bytes;
    size_t watch_bytes;
    long watch_status;
    bool response_ok;
    bool enriched_from_cached_identity;
    uint64_t request_id;
    uint64_t request_started_ns;
    size_t request_pumps;
    size_t request_chunks;
    size_t admission_deferrals;
    FetchBackgroundEnqueueStatus last_admission_status;
    YoutubePlayability last_playability;
    size_t request_builds;
    size_t watch_scanned_bytes;
    /* The prepared request belongs to this start phase and client while
       prepared_ready is set, and carries these cookies. */
    bool prepared_ready;
    YoutubeResolvePhase prepared_phase;
    size_t prepared_client;
    uint64_t prepared_cookie_fingerprint;
    YoutubePreparedPlayerRequest prepared;
    YoutubeTrackPreferences track_preferences;
    FetchResult response;
    YoutubeStream stream;
    YoutubeCaptionCatalog caption_catalog;
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    char canonical_watch[256];
    char visitor[1024];
    char api_key[128];
    uint64_t signature_timestamp;
    size_t watch_scan_offset;
    bool watch_have_visitor;
    bool watch_have_api_key;
    bool watch_have_signature_timestamp;
    TilefinchRequestContext watch_context;
    char watch_cookies[BROWSER_COOKIE_HEADER_CAPACITY];
    char last_error[256];
    char actionable_error[256];
    YoutubePlayability actionable_playability;
    char error[256];
};

typedef enum {
    YOUTUBE_REQUEST_START_FAILED = 0,
    YOUTUBE_REQUEST_START_DEFERRED,
    YOUTUBE_REQUEST_START_ADMITTED
} YoutubeRequestStartStatus;

static const char *youtube_admission_status_name(
    FetchBackgroundEnqueueStatus status)
{
    switch (status) {
    case FETCH_BACKGROUND_ENQUEUE_ADMITTED: return "admitted";
    case FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE: return "unavailable";
    case FETCH_BACKGROUND_ENQUEUE_ADMISSION_CLOSED: return "network-rejoin";
    case FETCH_BACKGROUND_ENQUEUE_UNSUPPORTED: return "unsupported";
    case FETCH_BACKGROUND_ENQUEUE_SATURATED: return "slots-full";
    case FETCH_BACKGROUND_ENQUEUE_MEMORY: return "memory-pressure";
    default: return "unknown";
    }
}

static void youtube_resolve_job_fail(
    YoutubeResolveJob *job, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static void youtube_resolve_job_fail(
    YoutubeResolveJob *job, const char *format, ...)
{
    if (job == NULL || job->phase == YOUTUBE_RESOLVE_PHASE_FAILED) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(job->error, sizeof(job->error), format, arguments);
    va_end(arguments);
    if (job->request_id != 0) {
        (void) fetch_background_transport_cancel(
            job->request_id, "YouTube resolver failed");
        job->request_id = 0;
    }
    job->phase = YOUTUBE_RESOLVE_PHASE_FAILED;
}

static bool youtube_resolve_job_reserve(
    YoutubeResolveJob *job, size_t additional, size_t maximum_bytes)
{
    if (job == NULL || additional > maximum_bytes - job->response.length)
        return false;
    size_t required = job->response.length + additional + 1u;
    if (required <= job->response.capacity) return true;
    size_t capacity = job->response.capacity == 0
        ? 64u * 1024u : job->response.capacity;
    while (capacity < required) {
        size_t next = capacity > maximum_bytes / 2u
            ? maximum_bytes + 1u : capacity * 2u;
        if (next <= capacity) return false;
        capacity = next;
    }
    if (capacity > maximum_bytes + 1u) capacity = maximum_bytes + 1u;
    char *data = job->response.data == NULL
        ? budget_malloc_category(
              job->budget, BUDGET_CATEGORY_RESOURCE, capacity)
        : budget_realloc_category(
              job->budget, BUDGET_CATEGORY_RESOURCE,
              job->response.data, capacity);
    if (data == NULL) return false;
    job->response.data = data;
    job->response.capacity = capacity;
    return true;
}

static YoutubeRequestStartStatus youtube_resolve_job_start_request(
    YoutubeResolveJob *job, const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, YoutubeResolvePhase wait_phase)
{
    /* The cookie header was materialized on the browser thread when the
       prepared request was built. The transport worker captures response
       Set-Cookie fields and this job applies them after take, so neither of
       these browser-owned pointers belongs in the worker descriptor. Keeping
       them set makes the PSP transport correctly reject an otherwise safe
       request shape before it can even queue. */
    FetchRequest transport_request = *request;
    transport_request.cookie_session = NULL;
    transport_request.cookie_context = NULL;
    FetchBackgroundEnqueueStatus admission =
        FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    job->request_id =
        fetch_background_transport_enqueue_media_stream_diagnosed(
            url, &transport_request, maximum_bytes, timeout_ms, &admission);
    job->last_admission_status = admission;
    if (job->request_id == 0) {
        if (admission == FETCH_BACKGROUND_ENQUEUE_ADMISSION_CLOSED
            || admission == FETCH_BACKGROUND_ENQUEUE_SATURATED
            || admission == FETCH_BACKGROUND_ENQUEUE_MEMORY) {
            if (job->admission_deferrals != SIZE_MAX)
                job->admission_deferrals++;
            return YOUTUBE_REQUEST_START_DEFERRED;
        }
        youtube_resolve_job_fail(
            job, "player: background transport admission failed (%s)",
            youtube_admission_status_name(admission));
        return YOUTUBE_REQUEST_START_FAILED;
    }
    job->prepared_ready = false;
    fetch_result_destroy(&job->response);
    job->response = (FetchResult) {.budget = job->budget};
    job->request_started_ns = tilefinch_platform_monotonic_time_ns();
    job->request_pumps = 0;
    job->request_chunks = 0;
    job->phase = wait_phase;
    return YOUTUBE_REQUEST_START_ADMITTED;
}

static bool youtube_resolve_job_poll_response(
    YoutubeResolveJob *job, size_t maximum_bytes,
    YoutubeResolvePhase parse_phase, bool foreground)
{
    job->request_pumps++;
    FetchBackgroundProgress progress = {0};
    if (!fetch_background_transport_progress(
            job->request_id, &progress)) {
        youtube_resolve_job_fail(
            job, "player: background request retired unexpectedly");
        return false;
    }
    if (progress.available_body_bytes != 0) {
        if (!youtube_resolve_job_reserve(
                job, progress.available_body_bytes, maximum_bytes)) {
            youtube_resolve_job_fail(
                job, "player: response exceeded shared memory budget");
            return false;
        }
        size_t taken = 0;
        if (fetch_background_transport_take_chunk(
                job->request_id,
                (unsigned char *) job->response.data + job->response.length,
                job->response.capacity - job->response.length - 1u, &taken)) {
            job->response.length += taken;
            job->response.data[job->response.length] = '\0';
            job->request_chunks++;
        }
        /* A streaming transport can expose completion as soon as the last
           published chunk is consumed. Inspect metadata once; never drain a
           second chunk or wait for a worker here. Keep large copies and the
           incremental watch-page scanner on separate turns. */
        if (!foreground
            || taken == 0 || taken != progress.available_body_bytes
            || job->response.length > 4096u
            || !fetch_background_transport_progress(job->request_id, &progress)
            || progress.available_body_bytes != 0)
            return true;
    }
    if (!progress.complete) return true;
    if (!youtube_resolve_job_reserve(job, 0, maximum_bytes)) {
        youtube_resolve_job_fail(
            job, "player: empty response allocation failed");
        return false;
    }
    job->response.data[job->response.length] = '\0';
    job->response_ok = fetch_background_transport_take_fetch_result(
        job->request_id, job->budget, &job->response);
    job->request_id = 0;
    job->phase = parse_phase;
    return true;
}

static void youtube_resolve_job_log_response(
    const YoutubeResolveJob *job, const char *phase, const char *client)
{
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t now = tilefinch_platform_monotonic_time_ns();
    uint64_t elapsed_us = now >= job->request_started_ns
        ? (now - job->request_started_ns) / UINT64_C(1000) : 0;
    const FetchTransportTiming *timing = &job->response.transport_timing;
    uint64_t ready_us = timing->connect_us;
    if (timing->appconnect_us > ready_us) ready_us = timing->appconnect_us;
    uint64_t dns_us = timing->name_lookup_us;
    uint64_t tcp_us = timing->connect_us >= timing->name_lookup_us
        ? timing->connect_us - timing->name_lookup_us : 0;
    uint64_t tls_us = timing->appconnect_us >= timing->connect_us
        ? timing->appconnect_us - timing->connect_us : 0;
    uint64_t server_us = timing->first_byte_us >= ready_us
        ? timing->first_byte_us - ready_us : 0;
    uint64_t body_us = timing->total_us >= timing->first_byte_us
        ? timing->total_us - timing->first_byte_us : 0;
    printf("tilefinch-youtube-resolver: phase=%s client=%s ok=%d "
           "status=%ld bytes=%zu received=%zu chunks=%zu pumps=%zu "
           "elapsed=%lluus cached=%d admission-waits=%zu "
           "timing=%d reused=%d dns=%lluus tcp=%lluus tls=%lluus "
           "server=%lluus body=%lluus transport=%lluus\n",
           phase, client == NULL ? "none" : client,
           job->response_ok ? 1 : 0, job->response.status_code,
           job->response.length, job->response.received_body_bytes,
           job->request_chunks, job->request_pumps,
           (unsigned long long) elapsed_us,
           job->enriched_from_cached_identity ? 1 : 0,
           job->admission_deferrals,
           timing->measured ? 1 : 0,
           job->response.tls_connection_reuse_known
                   && job->response.tls_connection_reused ? 1 : 0,
           (unsigned long long) dns_us,
           (unsigned long long) tcp_us,
           (unsigned long long) tls_us,
           (unsigned long long) server_us,
           (unsigned long long) body_us,
           (unsigned long long) timing->total_us);
#else
    (void) job;
    (void) phase;
    (void) client;
#endif
}

static bool youtube_resolve_job_scan_watch(YoutubeResolveJob *job);

static bool youtube_resolve_job_take_watch_prefix(YoutubeResolveJob *job)
{
    if (job == NULL || job->response.data == NULL
        || job->response.length == 0
        || !youtube_resolve_job_scan_watch(job)) return false;
    job->watch_bytes = job->response.length;
    job->watch_status = 0;
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t now = tilefinch_platform_monotonic_time_ns();
    uint64_t elapsed_us = now >= job->request_started_ns
        ? (now - job->request_started_ns) / UINT64_C(1000) : 0;
    printf("tilefinch-youtube-resolver: phase=watch-prefix ok=1 "
           "bytes=%zu chunks=%zu pumps=%zu elapsed=%lluus\n",
           job->response.length, job->request_chunks, job->request_pumps,
           (unsigned long long) elapsed_us);
#endif
    (void) fetch_background_transport_cancel(
        job->request_id, "watch configuration prefix complete");
    job->request_id = 0;
    fetch_result_destroy(&job->response);
    job->enriched_from_cached_identity = false;
    job->phase = YOUTUBE_RESOLVE_PHASE_ENRICHED_START;
    return true;
}

/* Searches the watch bytes received since the last search for the player
   configuration keys not yet held; true once all three are held. Each
   network chunk used to rescan the whole accumulated prefix for all three
   keys, making a large watch page cumulative O(n^2). Only the new suffix is
   searched, plus enough overlap for the largest admitted value. */
static bool youtube_resolve_job_scan_watch(YoutubeResolveJob *job)
{
    if (job->watch_have_visitor && job->watch_have_api_key
        && job->watch_have_signature_timestamp) return true;
    if (job->response.data == NULL
        || job->watch_scan_offset >= job->response.length) return false;
    enum { YOUTUBE_WATCH_SCAN_OVERLAP = 2048 };
    size_t start = job->watch_scan_offset;
    if (start > job->response.length) start = job->response.length;
    start = start > YOUTUBE_WATCH_SCAN_OVERLAP
        ? start - YOUTUBE_WATCH_SCAN_OVERLAP : 0;
    const char *window = job->response.data + start;
    size_t window_length = job->response.length - start;
    size_t missing = (job->watch_have_visitor ? 0u : 1u)
        + (job->watch_have_api_key ? 0u : 1u)
        + (job->watch_have_signature_timestamp ? 0u : 1u);
    job->watch_scanned_bytes += missing * window_length;
    if (!job->watch_have_visitor) {
        char visitor[sizeof(job->visitor)] = {0};
        if (youtube_watch_string(
                window, window_length, "VISITOR_DATA",
                visitor, sizeof(visitor))
            && youtube_header_value_safe(visitor)) {
            snprintf(job->visitor, sizeof(job->visitor), "%s", visitor);
            job->watch_have_visitor = true;
        }
    }
    if (!job->watch_have_api_key) {
        char api_key[sizeof(job->api_key)] = {0};
        if (youtube_watch_string(
                window, window_length, "INNERTUBE_API_KEY",
                api_key, sizeof(api_key))
            && youtube_api_token_safe(api_key, false)) {
            snprintf(job->api_key, sizeof(job->api_key), "%s", api_key);
            job->watch_have_api_key = true;
        }
    }
    if (!job->watch_have_signature_timestamp) {
        uint64_t signature_timestamp = 0;
        if (youtube_watch_unsigned(
                window, window_length, "STS", &signature_timestamp)) {
            job->signature_timestamp = signature_timestamp;
            job->watch_have_signature_timestamp = true;
        }
    }
    job->watch_scan_offset = job->response.length;
    return job->watch_have_visitor && job->watch_have_api_key
        && job->watch_have_signature_timestamp;
}

static bool youtube_resolve_job_prepare_watch(YoutubeResolveJob *job)
{
    job->watch_context = (TilefinchRequestContext) {
        .target_url = job->canonical_watch,
        .top_level_url = job->canonical_watch,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
    job->watch_cookies[0] = '\0';
    (void) browser_session_cookie_header_context(
        job->session, &job->watch_context, job->watch_cookies,
        sizeof(job->watch_cookies));
    FetchRequest request = {
        .method = "GET",
        .cookie = job->watch_cookies,
        .accept =
            "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
        .sec_fetch_dest = "document",
        .sec_fetch_mode = "navigate",
        .sec_fetch_site = "none",
        .sec_fetch_user = true,
        .upgrade_insecure_requests = true,
        .user_agent = YOUTUBE_BROWSER_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = job->canonical_watch,
        .initiator_url = job->canonical_watch,
        .connect_timeout_ms = YOUTUBE_RESOLVER_CONNECT_TIMEOUT_MS,
        .redirect_same_origin_only = true,
        .redirect_url_validator = youtube_resolver_url_supported,
        .cookie_session = job->session,
        .cookie_context = &job->watch_context
    };
    long remaining_ms = youtube_attempt_timeout_ms(
        youtube_remaining_timeout_ms(job->deadline_ns));
    if (remaining_ms <= 0) {
        youtube_resolve_job_fail(job, "watch: resolution timed out");
        return false;
    }
    return youtube_resolve_job_start_request(
        job, job->canonical_watch, &request,
        job->watch_maximum_bytes, remaining_ms,
        YOUTUBE_RESOLVE_PHASE_WATCH_WAIT)
        != YOUTUBE_REQUEST_START_FAILED;
}

YoutubeResolveJob *youtube_resolve_job_begin_bounded(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    const YoutubeResolveJobLimits *limits,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque)
{
    size_t watch_maximum_bytes = limits == NULL
        ? YOUTUBE_WATCH_MAXIMUM_BYTES : limits->watch_response_bytes;
    size_t player_maximum_bytes = limits == NULL
        ? YOUTUBE_PLAYER_MAXIMUM_BYTES : limits->player_response_bytes;
    if (budget == NULL || session == NULL || watch_url == NULL
        || maximum_height <= 0 || timeout_ms <= 0
        || watch_maximum_bytes == 0
        || watch_maximum_bytes > YOUTUBE_WATCH_MAXIMUM_BYTES
        || player_maximum_bytes == 0
        || player_maximum_bytes > YOUTUBE_PLAYER_MAXIMUM_BYTES
        || !fetch_background_transport_available()
        || !fetch_background_transport_initialize(budget)) return NULL;
    YoutubeResolveJob *job = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*job));
    if (job == NULL) return NULL;
    job->budget = budget;
    job->session = session;
    job->cancel = cancel;
    job->cancel_opaque = cancel_opaque;
    job->maximum_height = maximum_height;
    job->watch_maximum_bytes = watch_maximum_bytes;
    job->player_maximum_bytes = player_maximum_bytes;
    job->phase = YOUTUBE_RESOLVE_PHASE_DIRECT_START;
    job->response.budget = budget;
    snprintf(job->track_preferences.audio_language,
             sizeof(job->track_preferences.audio_language), "%s", "en");
    if (!youtube_watch_url_video_id(watch_url, job->video_id)) {
        youtube_resolve_job_fail(job, "unsupported YouTube watch URL");
        return job;
    }
    int length = snprintf(
        job->canonical_watch, sizeof(job->canonical_watch),
        "https://www.youtube.com/watch?v=%s&bpctr=9999999999&has_verified=1",
        job->video_id);
    if (length < 0 || (size_t) length >= sizeof(job->canonical_watch)) {
        youtube_resolve_job_fail(job, "YouTube watch URL exceeded bound");
        return job;
    }
    (void) browser_session_cookie_set(
        session, job->canonical_watch,
        "PREF=hl=en&tz=UTC; Domain=.youtube.com; Path=/");
    (void) browser_session_cookie_set(
        session, job->canonical_watch,
        "SOCS=CAI; Domain=.youtube.com; Path=/; Secure");
    YoutubeLiteResolverIdentity identity = {0};
    if (youtube_lite_resolver_identity_get(session, &identity)) {
        snprintf(job->api_key, sizeof(job->api_key), "%s",
                 identity.api_key);
        snprintf(job->visitor, sizeof(job->visitor), "%s",
                 identity.visitor);
        job->enriched_from_cached_identity = true;
        job->phase = YOUTUBE_RESOLVE_PHASE_ENRICHED_START;
    }
    uint64_t now = tilefinch_platform_monotonic_time_ns();
    uint64_t duration = (uint64_t) timeout_ms > UINT64_MAX / UINT64_C(1000000)
        ? UINT64_MAX : (uint64_t) timeout_ms * UINT64_C(1000000);
    job->deadline_ns = duration > UINT64_MAX - now
        ? UINT64_MAX : now + duration;
    return job;
}

YoutubeResolveJob *youtube_resolve_job_begin(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque)
{
    return youtube_resolve_job_begin_bounded(
        budget, session, watch_url, maximum_height, timeout_ms,
        NULL, cancel, cancel_opaque);
}

bool youtube_resolve_job_set_track_preferences(
    YoutubeResolveJob *job, const YoutubeTrackPreferences *preferences)
{
    if (job == NULL || job->request_id != 0 || job->attempts != 0
        || (job->phase != YOUTUBE_RESOLVE_PHASE_DIRECT_START
            && job->phase != YOUTUBE_RESOLVE_PHASE_ENRICHED_START))
        return false;
    YoutubeTrackPreferences safe = {0};
    if (!youtube_track_preferences_copy(&safe, preferences)) return false;
    if (safe.audio_language[0] == '\0')
        snprintf(safe.audio_language, sizeof(safe.audio_language), "%s", "en");
    job->track_preferences = safe;
    job->prepared_ready = false;
    char cookie[128];
    snprintf(cookie, sizeof(cookie),
             "PREF=hl=%s&tz=UTC; Domain=.youtube.com; Path=/",
             safe.audio_language);
    (void) browser_session_cookie_set(
        job->session, job->canonical_watch, cookie);
    return true;
}

/* Builds the player request of the current start phase once. While
   transport admission defers the start, the same request is offered again
   unless the cookies it would carry have changed since it was built. */
static bool youtube_resolve_job_prepare(
    YoutubeResolveJob *job, const YoutubeClientProfile *profile,
    const char *api_key, const char *visitor, uint64_t signature_timestamp)
{
    uint64_t fingerprint = 0;
    if (job->prepared_ready && job->prepared_phase == job->phase
        && job->prepared_client == job->client_index
        && browser_session_cookie_header_fingerprint_context(
               job->session, &job->prepared.context, &fingerprint)
        && fingerprint == job->prepared_cookie_fingerprint) return true;
    job->prepared_ready = false;
    job->request_builds++;
    if (!youtube_prepare_player_request(
            job->session, profile, job->canonical_watch,
            job->video_id, api_key, visitor, signature_timestamp,
            job->track_preferences.audio_language[0] == '\0'
                ? "en" : job->track_preferences.audio_language,
            &job->prepared,
            job->last_error, sizeof(job->last_error))) return false;
    job->prepared_phase = job->phase;
    job->prepared_client = job->client_index;
    job->prepared_ready = browser_session_cookie_header_fingerprint_context(
        job->session, &job->prepared.context,
        &job->prepared_cookie_fingerprint);
    return true;
}

static YoutubeResolveJobStatus youtube_resolve_pump(
    YoutubeResolveJob *job, bool foreground);

YoutubeResolveJobStatus youtube_resolve_job_pump(YoutubeResolveJob *job)
{
    return youtube_resolve_pump(job, false);
}

YoutubeResolveJobStatus youtube_resolve_job_pump_playback(YoutubeResolveJob *job)
{
    return youtube_resolve_pump(job, true);
}

static YoutubeResolveJobStatus youtube_resolve_pump(
    YoutubeResolveJob *job, bool foreground)
{
    if (job == NULL) return YOUTUBE_RESOLVE_JOB_FAILED;
    YoutubeResolvePhase entered = job->phase;
check_cancel_and_deadline:
    if (job->phase == YOUTUBE_RESOLVE_PHASE_COMPLETE)
        return YOUTUBE_RESOLVE_JOB_COMPLETE;
    if (job->phase == YOUTUBE_RESOLVE_PHASE_FAILED)
        return YOUTUBE_RESOLVE_JOB_FAILED;
    if (job->cancel != NULL && job->cancel(job->cancel_opaque)) {
        youtube_resolve_job_fail(job, "YouTube resolution cancelled");
        return YOUTUBE_RESOLVE_JOB_FAILED;
    }
    if (youtube_remaining_timeout_ms(job->deadline_ns) <= 0) {
        if (job->admission_deferrals != 0
            && job->last_admission_status
                   != FETCH_BACKGROUND_ENQUEUE_ADMITTED) {
            youtube_resolve_job_fail(
                job, "player: transport admission timed out (%s, waits=%zu)",
                youtube_admission_status_name(job->last_admission_status),
                job->admission_deferrals);
        } else {
            youtube_resolve_job_fail(job, "player: resolution timed out");
        }
        return YOUTUBE_RESOLVE_JOB_FAILED;
    }
    switch (job->phase) {
    case YOUTUBE_RESOLVE_PHASE_DIRECT_START: {
        if (job->client_index >= sizeof(youtube_client_profiles)
                                     / sizeof(youtube_client_profiles[0])
            || job->client_index >= YOUTUBE_RESOLVER_MAXIMUM_CLIENTS) {
            job->phase = YOUTUBE_RESOLVE_PHASE_WATCH_START;
            return YOUTUBE_RESOLVE_JOB_PENDING;
        }
        const YoutubeClientProfile *profile =
            &youtube_client_profiles[job->client_index];
        if (!youtube_resolve_job_prepare(job, profile, NULL, NULL, 0)) {
            youtube_resolve_job_fail(job, "%s", job->last_error);
            break;
        }
        long remaining_ms = youtube_attempt_timeout_ms(
            youtube_remaining_timeout_ms(job->deadline_ns));
        YoutubeRequestStartStatus started = youtube_resolve_job_start_request(
            job, job->prepared.url, &job->prepared.request,
            job->player_maximum_bytes, remaining_ms,
            YOUTUBE_RESOLVE_PHASE_DIRECT_WAIT);
        if (started == YOUTUBE_REQUEST_START_ADMITTED) job->attempts++;
        break;
    }
    case YOUTUBE_RESOLVE_PHASE_DIRECT_WAIT:
        (void) youtube_resolve_job_poll_response(
            job, job->player_maximum_bytes,
            YOUTUBE_RESOLVE_PHASE_DIRECT_PARSE, foreground);
        break;
    case YOUTUBE_RESOLVE_PHASE_DIRECT_PARSE: {
        job->total_player_bytes += job->response.received_body_bytes != 0
            ? job->response.received_body_bytes : job->response.length;
        bool terminal = false;
        youtube_resolve_job_log_response(
            job, "direct", youtube_client_profiles[job->client_index].name);
        if (job->response_ok) {
            youtube_accept_response_cookies(
                job->session, &job->prepared.context,
                &job->response, job->prepared.url);
            YoutubeStream resolved = {0};
            YoutubePlayability classified = YOUTUBE_PLAYABILITY_UNKNOWN;
            bool parsed = youtube_parse_player_response_diagnostic_budget(
                job->budget, job->response.data, job->response.length,
                job->video_id,
                job->maximum_height, &classified,
                &job->track_preferences, &resolved,
                &job->caption_catalog,
                job->last_error, sizeof(job->last_error));
            job->last_playability = classified;
            if (youtube_playability_actionable(classified)
                && job->actionable_error[0] == '\0') {
                snprintf(job->actionable_error,
                         sizeof(job->actionable_error), "%s",
                         job->last_error);
                job->actionable_playability = classified;
            }
            const YoutubeClientProfile *profile =
                &youtube_client_profiles[job->client_index];
            if (parsed && youtube_accept_direct_stream(
                    &resolved, profile, job->attempts,
                    job->total_player_bytes, job->response.status_code,
                    &job->stream,
                    job->last_error, sizeof(job->last_error))) {
                job->phase = YOUTUBE_RESOLVE_PHASE_COMPLETE;
                fetch_result_destroy(&job->response);
                break;
            }
            terminal = youtube_playability_is_globally_terminal(classified);
        } else {
            youtube_error(
                job->last_error, sizeof(job->last_error),
                "player: fetch failed: %s",
                job->response.error[0] == '\0'
                    ? "transport failure" : job->response.error);
        }
        fetch_result_destroy(&job->response);
        if (terminal) {
            youtube_resolve_job_fail(job, "%s", job->last_error);
        } else {
            job->client_index++;
            job->phase = YOUTUBE_RESOLVE_PHASE_DIRECT_START;
        }
        break;
    }
    case YOUTUBE_RESOLVE_PHASE_WATCH_START:
        (void) youtube_resolve_job_prepare_watch(job);
        break;
    case YOUTUBE_RESOLVE_PHASE_WATCH_WAIT:
        (void) youtube_resolve_job_poll_response(
            job, job->watch_maximum_bytes,
            YOUTUBE_RESOLVE_PHASE_WATCH_PARSE, false);
        if (job->phase == YOUTUBE_RESOLVE_PHASE_WATCH_WAIT)
            (void) youtube_resolve_job_take_watch_prefix(job);
        break;
    case YOUTUBE_RESOLVE_PHASE_WATCH_PARSE:
        youtube_resolve_job_log_response(job, "watch", NULL);
        if (!job->response_ok) {
            youtube_resolve_job_fail(
                job, "watch: fetch failed after %u client attempts: %s",
                job->attempts,
                job->response.error[0] == '\0'
                    ? (job->last_error[0] == '\0'
                          ? "transport failure" : job->last_error)
                    : job->response.error);
            break;
        }
        youtube_accept_response_cookies(
            job->session, &job->watch_context,
            &job->response, job->canonical_watch);
        /* The prefix scan has searched every chunk taken while waiting;
           only bytes the completed result added are searched here. A key
           whose value was unsafe was never held, so it counts as omitted. */
        if (!youtube_resolve_job_scan_watch(job)) {
            youtube_resolve_job_fail(
                job, "watch: page omitted bounded player configuration"
                     " after %u client attempts (%s)",
                job->attempts,
                youtube_playability_name(job->last_playability));
            break;
        }
        job->watch_bytes = job->response.length;
        job->watch_status = job->response.status_code;
        job->enriched_from_cached_identity = false;
        fetch_result_destroy(&job->response);
        job->phase = YOUTUBE_RESOLVE_PHASE_ENRICHED_START;
        break;
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_START: {
        const YoutubeClientProfile *profile =
            &youtube_client_profiles[
                sizeof(youtube_client_profiles)
                    / sizeof(youtube_client_profiles[0]) - 1u];
        if (!youtube_resolve_job_prepare(
                job, profile, job->api_key, job->visitor,
                job->signature_timestamp)) {
            youtube_resolve_job_fail(job, "%s", job->last_error);
            break;
        }
        long remaining_ms = youtube_attempt_timeout_ms(
            youtube_remaining_timeout_ms(job->deadline_ns));
        YoutubeRequestStartStatus started = youtube_resolve_job_start_request(
            job, job->prepared.url, &job->prepared.request,
            job->player_maximum_bytes, remaining_ms,
            YOUTUBE_RESOLVE_PHASE_ENRICHED_WAIT);
        if (started == YOUTUBE_REQUEST_START_ADMITTED) job->attempts++;
        break;
    }
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_WAIT:
        (void) youtube_resolve_job_poll_response(
            job, job->player_maximum_bytes,
            YOUTUBE_RESOLVE_PHASE_ENRICHED_PARSE, foreground);
        break;
    case YOUTUBE_RESOLVE_PHASE_ENRICHED_PARSE: {
        job->total_player_bytes += job->response.received_body_bytes != 0
            ? job->response.received_body_bytes : job->response.length;
        youtube_resolve_job_log_response(
            job, "enriched", youtube_client_profiles[
                sizeof(youtube_client_profiles)
                    / sizeof(youtube_client_profiles[0]) - 1u].name);
        if (!job->response_ok) {
            if (job->enriched_from_cached_identity) {
                snprintf(job->last_error, sizeof(job->last_error),
                         "player: cached-context fetch failed: %.200s",
                         job->response.error[0] == '\0'
                             ? "transport failure" : job->response.error);
                fetch_result_destroy(&job->response);
                job->enriched_from_cached_identity = false;
                job->client_index = 0;
                job->phase = YOUTUBE_RESOLVE_PHASE_DIRECT_START;
            } else {
                youtube_resolve_job_fail(
                    job, "player: enriched fetch failed: %s",
                    job->response.error[0] == '\0'
                        ? "transport failure" : job->response.error);
            }
            break;
        }
        youtube_accept_response_cookies(
            job->session, &job->prepared.context,
            &job->response, job->prepared.url);
        YoutubeStream resolved = {0};
        YoutubePlayability classified = YOUTUBE_PLAYABILITY_UNKNOWN;
        bool parsed = youtube_parse_player_response_diagnostic_budget(
            job->budget, job->response.data, job->response.length,
            job->video_id,
            job->maximum_height, &classified,
            &job->track_preferences, &resolved,
            &job->caption_catalog,
            job->error, sizeof(job->error));
        const YoutubeClientProfile *profile =
            &youtube_client_profiles[
                sizeof(youtube_client_profiles)
                    / sizeof(youtube_client_profiles[0]) - 1u];
        if (parsed) {
            parsed = youtube_finish_resolved_stream(
                &resolved, profile, job->attempts,
                job->total_player_bytes, job->response.status_code,
                job->watch_bytes, job->watch_status,
                &job->stream, job->error, sizeof(job->error));
        }
        if (!parsed && job->actionable_error[0] != '\0'
            && youtube_actionable_explains(
                job->actionable_playability, classified)) {
            snprintf(job->error, sizeof(job->error), "%s",
                     job->actionable_error);
        }
        fetch_result_destroy(&job->response);
        if (!parsed && job->enriched_from_cached_identity
            && !youtube_playability_is_globally_terminal(classified)) {
            snprintf(job->last_error, sizeof(job->last_error), "%s",
                     job->error);
            job->last_playability = classified;
            if (youtube_playability_actionable(classified)
                && job->actionable_error[0] == '\0') {
                snprintf(job->actionable_error,
                         sizeof(job->actionable_error), "%s",
                         job->last_error);
                job->actionable_playability = classified;
            }
            job->error[0] = '\0';
            job->enriched_from_cached_identity = false;
            job->client_index = 0;
            job->phase = YOUTUBE_RESOLVE_PHASE_DIRECT_START;
        } else {
            job->phase = parsed
                ? YOUTUBE_RESOLVE_PHASE_COMPLETE
                : YOUTUBE_RESOLVE_PHASE_FAILED;
        }
        break;
    }
    case YOUTUBE_RESOLVE_PHASE_COMPLETE:
    case YOUTUBE_RESOLVE_PHASE_FAILED:
        break;
    }
    /* A completed player response is owned by this job. Parse it without a
       display tick between operations. Recheck cancellation and deadline,
       and never chain to another request, retry, or watch-page parse. */
    if (foreground && ((entered == YOUTUBE_RESOLVE_PHASE_DIRECT_WAIT
         && job->phase == YOUTUBE_RESOLVE_PHASE_DIRECT_PARSE)
        || (entered == YOUTUBE_RESOLVE_PHASE_ENRICHED_WAIT
            && job->phase == YOUTUBE_RESOLVE_PHASE_ENRICHED_PARSE))) {
        entered = job->phase;
        goto check_cancel_and_deadline;
    }
    return job->phase == YOUTUBE_RESOLVE_PHASE_COMPLETE
        ? YOUTUBE_RESOLVE_JOB_COMPLETE
        : job->phase == YOUTUBE_RESOLVE_PHASE_FAILED
            ? YOUTUBE_RESOLVE_JOB_FAILED : YOUTUBE_RESOLVE_JOB_PENDING;
}

bool youtube_resolve_job_take(
    YoutubeResolveJob *job, YoutubeStream *stream)
{
    if (job == NULL || stream == NULL
        || job->phase != YOUTUBE_RESOLVE_PHASE_COMPLETE) return false;
    *stream = job->stream;
    return true;
}

bool youtube_resolve_job_copy_caption_catalog(
    const YoutubeResolveJob *job, YoutubeCaptionCatalog *catalog)
{
    if (job == NULL || catalog == NULL
        || job->phase != YOUTUBE_RESOLVE_PHASE_COMPLETE) return false;
    *catalog = job->caption_catalog;
    return true;
}

const char *youtube_caption_catalog_url(
    const YoutubeCaptionCatalog *catalog, const char *track_id)
{
    if (catalog == NULL || track_id == NULL || track_id[0] == '\0')
        return NULL;
    size_t count = catalog->count;
    if (count > MEDIA_TRACK_LIMIT) count = MEDIA_TRACK_LIMIT;
    for (size_t at = 0; at < count; at++) {
        if (strcmp(catalog->ids[at], track_id) == 0
            && youtube_caption_url_supported(catalog->urls[at]))
            return catalog->urls[at];
    }
    return NULL;
}

bool youtube_resolve_job_take_captions(
    const YoutubeResolveJob *job, MediaCaptionSelection *selection)
{
    if (job == NULL || selection == NULL
        || job->phase != YOUTUBE_RESOLVE_PHASE_COMPLETE) return false;
    *selection = job->stream.captions;
    return true;
}

const char *youtube_resolve_job_error(const YoutubeResolveJob *job)
{
    return job == NULL || job->error[0] == '\0'
        ? "YouTube resolution failed" : job->error;
}

bool youtube_resolve_job_metrics(
    const YoutubeResolveJob *job, YoutubeResolveJobMetrics *metrics)
{
    if (job == NULL || metrics == NULL) return false;
    *metrics = (YoutubeResolveJobMetrics) {
        .phase = youtube_resolve_phase_name(job->phase),
        .client_index = job->client_index,
        .attempts = job->attempts,
        .request_pumps = job->request_pumps,
        .request_chunks = job->request_chunks,
        .admission_deferrals = job->admission_deferrals,
        .last_admission_status = job->last_admission_status,
        .response_bytes = job->response.length,
        .response_status = job->response.status_code,
        .request_active = job->request_id != 0,
        .cached_identity = job->enriched_from_cached_identity,
        .request_builds = job->request_builds,
        .watch_scanned_bytes = job->watch_scanned_bytes
    };
    return true;
}

bool youtube_resolve_job_matches(
    const YoutubeResolveJob *job, const char *watch_url,
    int maximum_height)
{
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
    return job != NULL && maximum_height > 0
        && job->phase != YOUTUBE_RESOLVE_PHASE_FAILED
        && job->maximum_height == maximum_height
        && youtube_watch_url_video_id(watch_url, video_id)
        && strcmp(job->video_id, video_id) == 0;
}

bool youtube_track_preferences_equal(
    const YoutubeTrackPreferences *left,
    const YoutubeTrackPreferences *right)
{
    return left != NULL && right != NULL
        && strcmp(left->audio_language, right->audio_language) == 0
        && strcmp(left->caption_language, right->caption_language) == 0
        && strcmp(left->alternate_language, right->alternate_language) == 0
        && strcmp(left->audio_track_id, right->audio_track_id) == 0
        && strcmp(left->caption_track_id, right->caption_track_id) == 0
        && left->prefer_original_audio == right->prefer_original_audio
        && left->caption_same_as_audio == right->caption_same_as_audio;
}

bool youtube_resolve_job_matches_track_preferences(
    const YoutubeResolveJob *job,
    const YoutubeTrackPreferences *preferences)
{
    YoutubeTrackPreferences safe = {0};
    if (job == NULL || !youtube_track_preferences_copy(&safe, preferences))
        return false;
    if (safe.audio_language[0] == '\0')
        snprintf(safe.audio_language, sizeof(safe.audio_language), "%s", "en");
    return youtube_track_preferences_equal(&job->track_preferences, &safe);
}

void youtube_resolve_job_cancel(YoutubeResolveJob *job, const char *reason)
{
    if (job == NULL || job->phase == YOUTUBE_RESOLVE_PHASE_COMPLETE
        || job->phase == YOUTUBE_RESOLVE_PHASE_FAILED) return;
    if (job->request_id != 0) {
        (void) fetch_background_transport_cancel(job->request_id, reason);
        job->request_id = 0;
    }
    snprintf(job->error, sizeof(job->error), "%s",
             reason == NULL ? "YouTube resolution cancelled" : reason);
    job->phase = YOUTUBE_RESOLVE_PHASE_FAILED;
}

void youtube_resolve_job_destroy(YoutubeResolveJob *job)
{
    if (job == NULL) return;
    Budget *budget = job->budget;
    youtube_resolve_job_cancel(job, "YouTube resolver destroyed");
    fetch_result_destroy(&job->response);
    budget_free(budget, job);
}

typedef struct {
    FetchResult response;
    YoutubeStream resolved;
} YoutubeResolveSynchronousScratch;

static void youtube_resolve_synchronous_scratch_free(
    Budget *budget, YoutubeResolveSynchronousScratch *scratch)
{
    if (scratch == NULL) return;
    fetch_result_destroy(&scratch->response);
    budget_free(budget, scratch);
}

bool youtube_resolve_progressive_mp4_cancelable_with_preferences(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    const YoutubeTrackPreferences *preferences,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque,
    YoutubeStream *stream, char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (budget == NULL || session == NULL || watch_url == NULL
        || stream == NULL || maximum_height <= 0 || timeout_ms <= 0) {
        youtube_error(error, error_size, "invalid YouTube resolution request");
        return false;
    }
    YoutubeTrackPreferences safe_preferences = {0};
    if (!youtube_track_preferences_copy(&safe_preferences, preferences)) {
        youtube_error(error, error_size, "invalid YouTube track preference");
        return false;
    }
    const char *language = safe_preferences.audio_language[0] == '\0'
        ? "en" : safe_preferences.audio_language;
    if (cancel != NULL && cancel(cancel_opaque)) {
        youtube_error(error, error_size, "YouTube resolution cancelled");
        return false;
    }
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (!youtube_watch_url_video_id(watch_url, video_id)) {
        youtube_error(error, error_size, "unsupported YouTube watch URL");
        return false;
    }
    char canonical_watch[256];
    int watch_length = snprintf(
        canonical_watch, sizeof(canonical_watch),
        "https://www.youtube.com/watch?v=%s&bpctr=9999999999&has_verified=1",
        video_id);
    if (watch_length < 0 || (size_t) watch_length >= sizeof(canonical_watch)) {
        youtube_error(error, error_size, "YouTube watch URL exceeded bound");
        return false;
    }
    char language_cookie[128];
    snprintf(language_cookie, sizeof(language_cookie),
             "PREF=hl=%s&tz=UTC; Domain=.youtube.com; Path=/", language);
    (void) browser_session_cookie_set(
        session, canonical_watch, language_cookie);
    (void) browser_session_cookie_set(
        session, canonical_watch,
        "SOCS=CAI; Domain=.youtube.com; Path=/; Secure");
    uint64_t started_ns = tilefinch_platform_monotonic_time_ns();
    uint64_t timeout_ns =
        (uint64_t) timeout_ms > UINT64_MAX / UINT64_C(1000000)
            ? UINT64_MAX
            : (uint64_t) timeout_ms * UINT64_C(1000000);
    uint64_t deadline_ns = started_ns > UINT64_MAX - timeout_ns
        ? UINT64_MAX : started_ns + timeout_ns;
    unsigned attempts = 0;
    size_t total_player_bytes = 0;
    char last_error[256] = {0};
    char actionable_error[256] = {0};
    YoutubePlayability actionable_playability = YOUTUBE_PLAYABILITY_UNKNOWN;
    YoutubePlayability last_playability = YOUTUBE_PLAYABILITY_UNKNOWN;
    /* FetchResult carries bounded header/cookie arrays large enough to be a
       material PSP stack frame. One budget-owned response is reset and reused
       across the serial client ladder, watch fallback, and enriched request;
       these phases never overlap their response ownership. */
    YoutubeResolveSynchronousScratch *scratch = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*scratch));
    if (scratch == NULL) {
        youtube_error(error, error_size, "player: response admission failed");
        return false;
    }
    FetchResult *response = &scratch->response;
    response->budget = budget;

    /*
     * The player endpoint is the happy path. It avoids downloading and
     * scanning a multi-megabyte watch page merely to obtain optional context.
     * Client fallbacks share one deadline. Region, live, and upcoming
     * classifications are global. Age and ordinary unavailable responses can
     * be client-specific, so the bounded ladder may still produce an
     * accessible response without weakening any authentication boundary.
     */
    for (size_t i = 0;
         i < sizeof(youtube_client_profiles)
               / sizeof(youtube_client_profiles[0])
             && i < YOUTUBE_RESOLVER_MAXIMUM_CLIENTS;
         i++) {
        long remaining_ms = youtube_remaining_timeout_ms(deadline_ns);
        if (remaining_ms <= 0) {
            youtube_error(error, error_size, "player: resolution timed out");
            youtube_resolve_synchronous_scratch_free(budget, scratch);
            return false;
        }
        fetch_result_destroy(response);
        attempts++;
        bool fetched = youtube_fetch_player_profile(
            budget, session, &youtube_client_profiles[i],
            canonical_watch, video_id, NULL, NULL, 0,
            language,
            youtube_attempt_timeout_ms(remaining_ms),
            cancel, cancel_opaque,
            response, last_error, sizeof(last_error));
        total_player_bytes += response->received_body_bytes != 0
            ? response->received_body_bytes : response->length;
        if (fetched) {
            YoutubeStream *resolved = &scratch->resolved;
            memset(resolved, 0, sizeof(*resolved));
            YoutubePlayability classified = YOUTUBE_PLAYABILITY_UNKNOWN;
            bool parsed = youtube_parse_player_response_diagnostic_budget(
                budget, response->data, response->length, video_id,
                maximum_height,
                &classified, &safe_preferences,
                resolved, NULL, last_error, sizeof(last_error));
            last_playability = classified;
            if (youtube_playability_actionable(classified)
                && actionable_error[0] == '\0') {
                snprintf(
                    actionable_error, sizeof(actionable_error),
                    "%s", last_error);
                actionable_playability = classified;
            }
            if (parsed && youtube_accept_direct_stream(
                    resolved, &youtube_client_profiles[i], attempts,
                    total_player_bytes, response->status_code,
                    stream, last_error, sizeof(last_error))) {
                youtube_resolve_synchronous_scratch_free(budget, scratch);
                return true;
            }
            if (youtube_playability_is_globally_terminal(classified)) {
                youtube_error(error, error_size, "%s", last_error);
                youtube_resolve_synchronous_scratch_free(budget, scratch);
                return false;
            }
        }
        fetch_result_destroy(response);
        if (cancel != NULL && cancel(cancel_opaque)) {
            youtube_error(error, error_size, "player: resolution cancelled");
            youtube_resolve_synchronous_scratch_free(budget, scratch);
            return false;
        }
    }

    /*
     * Compatibility fallback only: obtain visitor/key/STS from the watch
     * document after every direct profile failed. This keeps page-size drift
     * out of ordinary playback while retaining the older enriched request.
     */
    TilefinchRequestContext watch_context = {
        .target_url = canonical_watch,
        .top_level_url = canonical_watch,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
    char watch_cookies[BROWSER_COOKIE_HEADER_CAPACITY] = {0};
    (void) browser_session_cookie_header_context(
        session, &watch_context, watch_cookies, sizeof(watch_cookies));
    FetchRequest watch_request = {
        .method = "GET",
        .cookie = watch_cookies,
        .accept = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
        .sec_fetch_dest = "document",
        .sec_fetch_mode = "navigate",
        .sec_fetch_site = "none",
        .sec_fetch_user = true,
        .upgrade_insecure_requests = true,
        .user_agent = YOUTUBE_BROWSER_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = canonical_watch,
        .initiator_url = canonical_watch,
        .connect_timeout_ms = YOUTUBE_RESOLVER_CONNECT_TIMEOUT_MS,
        .redirect_same_origin_only = true,
        .redirect_url_validator = youtube_resolver_url_supported,
        .cookie_session = session,
        .cookie_context = &watch_context
    };
    fetch_result_destroy(response);
    long watch_timeout_ms = youtube_attempt_timeout_ms(
        youtube_remaining_timeout_ms(deadline_ns));
    if (watch_timeout_ms <= 0) {
        youtube_error(error, error_size, "watch: resolution timed out");
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    bool watch_ok = fetch_request_cancelable(
        budget, canonical_watch, &watch_request,
        YOUTUBE_WATCH_MAXIMUM_BYTES, watch_timeout_ms,
        cancel, cancel_opaque, response);
    if (!watch_ok) {
        youtube_error(
            error, error_size,
            "watch: fetch failed after %u client attempts: %s",
            attempts,
            response->error[0] == '\0'
                ? (last_error[0] == '\0'
                    ? "transport failure" : last_error)
                : response->error);
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    if (cancel != NULL && cancel(cancel_opaque)) {
        youtube_error(error, error_size, "watch: resolution cancelled");
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    youtube_accept_response_cookies(
        session, &watch_context, response, canonical_watch);
    char visitor[1024];
    char api_key[128];
    uint64_t signature_timestamp = 0;
    if (!youtube_watch_string(
            response->data, response->length, "VISITOR_DATA",
            visitor, sizeof(visitor))
        || !youtube_watch_string(
            response->data, response->length, "INNERTUBE_API_KEY",
            api_key, sizeof(api_key))
        || !youtube_watch_unsigned(
            response->data, response->length, "STS", &signature_timestamp)) {
        youtube_error(
            error, error_size,
            "watch: page omitted bounded player configuration"
            " after %u client attempts (%s)",
            attempts, youtube_playability_name(last_playability));
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    if (!youtube_header_value_safe(visitor)
        || !youtube_api_token_safe(api_key, false)) {
        youtube_error(
            error, error_size,
            "watch: player configuration was unsafe");
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    /*
     * The watch HTML has given up everything it holds -- three early config
     * strings -- so free it before the player fetch rather than carrying both
     * responses at once. Only its length and status are wanted later, for the
     * resolved-stream log, and those are scalars. The later destroys become
     * no-ops on the zeroed struct, which is safe by fetch_result_destroy's
     * contract; keeping them means no return path has to know this happened.
     * This is what keeps a 6 MiB watch page from overlapping the player fetch
     * in the peak.
     */
    size_t watch_body_length = response->length;
    long watch_status_code = response->status_code;
    fetch_result_destroy(response);
    long player_timeout_ms = youtube_attempt_timeout_ms(
        youtube_remaining_timeout_ms(deadline_ns));
    const YoutubeClientProfile *enriched_profile =
        &youtube_client_profiles[
            sizeof(youtube_client_profiles)
                / sizeof(youtube_client_profiles[0]) - 1u];
    attempts++;
    bool player_ok = player_timeout_ms > 0
        && youtube_fetch_player_profile(
            budget, session, enriched_profile,
            canonical_watch, video_id, api_key, visitor,
            signature_timestamp, language, player_timeout_ms,
            cancel, cancel_opaque, response, last_error,
            sizeof(last_error));
    total_player_bytes += response->received_body_bytes != 0
        ? response->received_body_bytes : response->length;
    if (!player_ok) {
        youtube_error(
            error, error_size,
            "player: enriched fetch failed: %s",
            player_timeout_ms <= 0 ? "resolution timed out"
                : (last_error[0] == '\0'
                    ? "transport failure" : last_error));
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    if (cancel != NULL && cancel(cancel_opaque)) {
        youtube_error(error, error_size, "player: resolution cancelled");
        youtube_resolve_synchronous_scratch_free(budget, scratch);
        return false;
    }
    YoutubeStream *resolved = &scratch->resolved;
    memset(resolved, 0, sizeof(*resolved));
    YoutubePlayability classified = YOUTUBE_PLAYABILITY_UNKNOWN;
    bool parsed = youtube_parse_player_response_diagnostic_budget(
        budget, response->data, response->length, video_id, maximum_height,
        &classified, &safe_preferences, resolved, NULL, error, error_size);
    if (parsed && !youtube_finish_resolved_stream(
            resolved, enriched_profile, attempts,
            total_player_bytes, response->status_code,
            watch_body_length, watch_status_code,
            stream, error, error_size)) {
        parsed = false;
    }
    if (!parsed && actionable_error[0] != '\0'
        && youtube_actionable_explains(actionable_playability, classified)) {
        youtube_error(error, error_size, "%s", actionable_error);
    }
    youtube_resolve_synchronous_scratch_free(budget, scratch);
    return parsed;
}

bool youtube_resolve_progressive_mp4_cancelable(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms,
    YoutubeResolverCancelCallback cancel, void *cancel_opaque,
    YoutubeStream *stream, char *error, size_t error_size)
{
    return youtube_resolve_progressive_mp4_cancelable_with_preferences(
        budget, session, watch_url, maximum_height, timeout_ms, NULL,
        cancel, cancel_opaque, stream, error, error_size);
}

bool youtube_resolve_progressive_mp4(
    Budget *budget, BrowserSession *session, const char *watch_url,
    int maximum_height, long timeout_ms, YoutubeStream *stream,
    char *error, size_t error_size)
{
    return youtube_resolve_progressive_mp4_cancelable(
        budget, session, watch_url, maximum_height, timeout_ms,
        NULL, NULL, stream, error, error_size);
}

#ifndef __PSP__
#include "youtube_resolver_test_hooks.inc"
#endif
