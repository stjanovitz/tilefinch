#ifndef TILEFINCH_MEDIA_ACCESS_H
#define TILEFINCH_MEDIA_ACCESS_H

#include "tilefinch/page_services.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/media_http.h"
#include "tilefinch/media_commands.h"
#include "tilefinch/media_chapters.h"
#include "tilefinch/webvtt.h"
#include "tilefinch/media_tracks.h"

/* Native player adapter. Borrowed until view destruction. Use on the owner
 * thread only; a worker receives a flattened request, never this authority.
 * Close every range, queue and job before disposing its owning view. */
typedef struct TilefinchMediaAccess TilefinchMediaAccess;
TilefinchMediaAccess *tilefinch_view_media_access(TilefinchView *view);
Budget *tilefinch_media_budget(TilefinchMediaAccess *access);

typedef enum {
    TILEFINCH_PAGE_MEDIA_NONE, TILEFINCH_PAGE_MEDIA_CARD, TILEFINCH_PAGE_MEDIA_AUTHOR,
    TILEFINCH_PAGE_MEDIA_AUTHOR_PLAYER, TILEFINCH_PAGE_MEDIA_ELEMENT,
    TILEFINCH_PAGE_MEDIA_ELEMENT_PLAYER
} TilefinchMediaFocusTarget;
/* Focus the page's own media element or the first control of its player.
 * Returns NONE without disturbing focus if no target is available. */
TilefinchMediaFocusTarget tilefinch_media_focus(TilefinchMediaAccess *access);

typedef enum {
    TILEFINCH_MEDIA_ROOM_NONE, TILEFINCH_MEDIA_ROOM_OPTIONAL,
    TILEFINCH_MEDIA_ROOM_SCRIPTS_STOPPED
} TilefinchMediaRoom;
TilefinchMediaRoom tilefinch_media_make_room(TilefinchMediaAccess *access,
    size_t needed, unsigned *stage);
typedef enum {
    TILEFINCH_CARD_NONE, TILEFINCH_CARD_INSTALLED,
    TILEFINCH_CARD_UNAVAILABLE, TILEFINCH_CARD_DEFERRED
} TilefinchMediaCard;
TilefinchMediaCard tilefinch_media_card(TilefinchMediaAccess *access,
    const char **reason);
bool tilefinch_media_take_audio(TilefinchMediaAccess *access, char *url, size_t capacity);
bool tilefinch_media_take_command(TilefinchMediaAccess *access, ScriptMediaRequest *request);
bool tilefinch_media_publish(TilefinchMediaAccess *access, uint64_t document,
    int64_t target, ScriptMediaState state, double seconds, double duration);
/* Both pointers expire at the next page mutation. Copy the policy into
 * player-owned route storage before the decoder can reclaim page memory. */
const TilefinchContentSecurityPolicy *tilefinch_media_policy(TilefinchMediaAccess *access);
const char *tilefinch_media_next_page(TilefinchMediaAccess *access);
/* A null reason releases the page hold. */
void tilefinch_media_network(TilefinchMediaAccess *access, const char *reason);

bool tilefinch_media_prepare(TilefinchMediaAccess *access,
    const TilefinchRequestContext *context, const char *referrer_policy,
    const TilefinchContentSecurityPolicy *policy, const FetchRequest *transport,
    FetchPreparedPageRequest *prepared, FetchRequestValidationError *error);
void tilefinch_media_complete(TilefinchMediaAccess *access,
    TilefinchRequestContext context, const FetchResult *result);
MediaHttpProbeRoute tilefinch_media_route_probe(TilefinchMediaAccess *access,
    const TilefinchRequestContext *context, const FetchResult *result,
    bool fetched, uint64_t *length, bool *mp3_seekable);
MediaInsecureAudioStep tilefinch_media_audio_step(TilefinchMediaAccess *access,
    const char *url, const char *page, MediaHttpProbeRoute route);
bool tilefinch_media_answer_audio(TilefinchMediaAccess *access,
    const char *page, bool allowed);
MediaHttpRange *tilefinch_media_open_range(TilefinchMediaAccess *access,
    const char *url, uint64_t length, const MediaHttpRangeOptions *options,
    char *error, size_t error_size);

/* The player owns each caption catalog and keeps the parser alive through
 * completion or cancel. A catalog is independent of a codec attempt. */
typedef struct PageCaptions PageCaptions;
PageCaptions *tilefinch_media_collect_captions(TilefinchMediaAccess *access,
    int64_t handle);
uint64_t tilefinch_media_start_captions(TilefinchMediaAccess *access,
    PageCaptions *captions, const char *document_url,
    const TilefinchContentSecurityPolicy *policy, WebVttBuilder *builder);
void page_captions_destroy(PageCaptions *captions);
bool page_captions_match(const PageCaptions *a, const PageCaptions *b);
void page_captions_publish(const PageCaptions *captions, MediaCaptionSelection *out,
                           char selected_id[MEDIA_TRACK_ID_CAPACITY]);
bool page_captions_select(PageCaptions *captions, int index);
bool page_captions_pump(PageCaptions *captions, size_t quota,
                        size_t *received, bool *success);
void page_captions_cancel(PageCaptions *captions);

#endif
