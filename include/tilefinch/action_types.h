/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_ACTION_TYPES_H
#define TILEFINCH_ACTION_TYPES_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "tilefinch/turn.h"

typedef enum {
    TILEFINCH_REQUEST_MODE_NAVIGATE = 0,
    TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
    TILEFINCH_REQUEST_MODE_CORS,
    TILEFINCH_REQUEST_MODE_NO_CORS
} TilefinchRequestMode;

typedef enum {
    TILEFINCH_CREDENTIALS_OMIT = 0,
    TILEFINCH_CREDENTIALS_SAME_ORIGIN,
    TILEFINCH_CREDENTIALS_INCLUDE
} TilefinchCredentialsMode;

typedef enum {
    MEDIA_DISCOVERY_NONE = 0,
    MEDIA_DISCOVERY_MP4,
    MEDIA_DISCOVERY_HLS,
    MEDIA_DISCOVERY_WEBM,
    /* An audio-only file: .m4a, or .mp3 (the audio open routes it by what
       it answers, media_http_probe_route_audio). */
    MEDIA_DISCOVERY_AUDIO_MP4,
    /* An activation matched only protected renditions for the page's
       video. No URL or native player session accompanies this result. */
    MEDIA_DISCOVERY_DRM
} MediaDiscoveryKind;

typedef enum {
    CONTROLLER_ACTION_NONE,
    CONTROLLER_ACTION_NAVIGATE,
    CONTROLLER_ACTION_CONTROL,
    CONTROLLER_ACTION_FORM_SUBMIT,
    CONTROLLER_ACTION_MEDIA
} ControllerActionType;

/*
 * The event-dispatch result is intentionally separate from the resulting
 * HTML default action.  A page without a runtime, or a runtime which fails
 * while delivering a trusted activation, must not turn an ordinary link or
 * form control into a dead target.  Conversely, a delivered and cancelled
 * event is authoritative and its default action is never synthesized.
 */
typedef enum {
    CONTROLLER_ACTIVATION_NOT_DISPATCHED = 0,
    CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE,
    CONTROLLER_ACTIVATION_DELIVERED,
    CONTROLLER_ACTIVATION_CANCELLED,
    /* The bridge refused before entering the trusted dispatcher; native
       defaults are still safe because no bootstrap default, hostile getter,
       or author handler could have run. */
    CONTROLLER_ACTIVATION_RUNTIME_REFUSED,
    /* At least one event was delivered before failure. Its side effects are
       retained, but a control default is not replayed speculatively. */
    CONTROLLER_ACTIVATION_RUNTIME_FAILED
} ControllerActivationOutcome;

/* Native action provenance, not a page-writable DOM/event field. Script form
   submissions remain ordinary navigations but never gain the local-network
   exception reserved for native user navigation. */
typedef enum {
    CONTROLLER_NAVIGATION_USER = 0,
    CONTROLLER_NAVIGATION_SCRIPT
} ControllerNavigationSource;

typedef struct {
    ControllerActionType type;
    ControllerActivationOutcome activation_outcome;
    ControllerNavigationSource navigation_source;
    /* An engine-authored adapter may mark a normal navigation link as a
       request for the platform's native provider player. The URL remains the
       canonical web URL; frontends which do not implement the native route
       can execute the action as an ordinary navigation. */
    bool prefer_native_media;
    uint16_t feed_more; /* Nonzero only for a native continuation. */
    bool prefer_download;
    /* A navigation to the player page the page declares for its video,
       made when Play found nothing playable on the page itself: the
       engine loads it as a fresh top-level page and plays the first
       stream that page's own requests name.
       A frontend without the hop executes it as an ordinary navigation. */
    bool embed_hop;
    /* True for authored page audio or a high-confidence structured audio
       preview. The platform route uses the same player lifecycle, controls,
       clock, and seek machinery as video, but opens only the AAC/MP4 track. */
    bool media_audio_only;
    char url[TILEFINCH_URL_CAPACITY];
    char method[8];
    char content_type[64];
    /* A media action carries the page's further renditions here instead
       of a form body (body_length bytes, media_candidates format). */
    char body[4096];
    size_t body_length;
    /* Set instead of body when the request body does not fit it (a form
       carrying several-KiB tokens). Owned by the view and valid
       until it produces another large form body. */
    const char *external_body;
    /* A form submission was asked for and refused: policy (CSP form-action),
       a body or URL over its limit, or memory. The frontend says so. */
    bool form_not_sent;
    /* The press did nothing because what it activates lives in page scripts
       that were stopped (memory, media room, the browser) or never started
       for memory. Not set when the user turned JavaScript off or the page
       has no scripts. The frontend says so; otherwise Cross looks broken. */
    bool page_scripts_stopped;
    int64_t media_node_handle;
    TilefinchRequestMode media_mode;
    TilefinchCredentialsMode media_credentials;
    MediaDiscoveryKind media_kind;
    /* The activated media element's title attribute, cut to fit at a
       character boundary; empty when it has none. */
    char media_title[96];
} TilefinchAction;

static inline const char *controller_action_body(const TilefinchAction *action)
{
    return action->external_body != NULL ? action->external_body
                                          : action->body;
}

static inline size_t controller_action_body_length(
    const TilefinchAction *action)
{
    return action->body_length;
}

static inline void controller_action_clear_body(TilefinchAction *action)
{
    action->body[0] = '\0';
    action->body_length = 0;
    action->external_body = NULL;
}

typedef enum {
    TILEFINCH_PREVIEW_NONE = 0,
    /* Nothing was focused; the press focused the first visible item. */
    TILEFINCH_PREVIEW_FOCUSED,
    /* A web link: *action navigates there. The caller cancels the pending
       navigation before executing it. */
    TILEFINCH_PREVIEW_NAVIGATE,
    /* A control or same-page link: focused, and activated once the page
       commits (tilefinch_view_take_activation). */
    TILEFINCH_PREVIEW_DEFERRED
} TilefinchPreviewAction;

typedef enum {
    TILEFINCH_DEFERRED_NONE, TILEFINCH_DEFERRED_FORM, TILEFINCH_DEFERRED_URL,
    TILEFINCH_DEFERRED_REFRESH_STOPPED, TILEFINCH_DEFERRED_REFRESH_OFFERED
} TilefinchDeferredKind;
typedef union {
    TilefinchAction form;
    struct {
        char url[TILEFINCH_URL_CAPACITY];
        bool record_history;
    } destination;
} TilefinchDeferred;

/* Decode the controller's intent once. Frontends still decide which
   native handlers are installed and how to present their prompts. */
typedef struct {
    bool navigates, download, media, protected_media, audio;
} TilefinchActionInfo;
static inline TilefinchActionInfo tilefinch_action_info(const TilefinchAction *action)
{
    bool nav = action->type == CONTROLLER_ACTION_NAVIGATE
        || action->type == CONTROLLER_ACTION_FORM_SUBMIT;
    bool media = action->type == CONTROLLER_ACTION_MEDIA;
    return (TilefinchActionInfo){nav, nav && action->prefer_download, media,
        media && action->media_kind == MEDIA_DISCOVERY_DRM, media && action->media_audio_only};
}
#endif
