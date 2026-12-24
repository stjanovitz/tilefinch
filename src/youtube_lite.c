/* The YouTube provider's routes and its page load: which provider route
   a link is, the request it fetches (bootstrap identity, cookies,
   supplemental comments, about and history requests), the identity and
   document caches, the watch facts the player reuses, and the load job
   that drives a navigation from the first request to the built
   document; with youtube_channel_picker.inc, the account-channel
   picker. Part of the YouTube provider (src/youtube_lite_private.h). */

#include "youtube_lite_private.h"

TILEFINCH_OUT_OF_LINE const char *youtube_lite_language_code(unsigned language)
{
    static const char *const extra[] = {"it", "nl", "zh-TW"};
    if (language >= TILEFINCH_UI_LANGUAGE_COUNT)
        return extra[language - TILEFINCH_UI_LANGUAGE_COUNT];
    return language == TILEFINCH_UI_LANGUAGE_CHINESE_SIMPLIFIED
        ? "zh-CN" : tilefinch_ui_language_spec(language)->code;
}

unsigned youtube_lite_metadata_language(const BrowserSession *session)
{
    if (!session->provider_system_language) return tilefinch_ui_translation_bound_language();
    /* Only known language tags may be interpolated into a request. */
    const char *system = tilefinch_platform_preferred_language();
    for (unsigned i = 0; i < LITE_LANGUAGE_COUNT; i++)
        if (!strcmp(youtube_lite_language_code(i), system)) return i;
    return TILEFINCH_UI_LANGUAGE_ENGLISH;
}

static bool lite_youtube_host(const TilefinchUrl *url)
{
    return youtube_host_is(url, "youtube.com")
        || youtube_host_is(url, "www.youtube.com")
        || youtube_host_is(url, "m.youtube.com");
}

/* The path without one trailing slash: YouTube serves "/results/" and
   "/@name/videos/" as it does the bare paths. */
size_t youtube_lite_path_length(const TilefinchUrl *url)
{
    size_t length = url->path_length;
    if (length > 1u && url->value[url->path_offset + length - 1u] == '/')
        length--;
    return length;
}

static bool lite_path_is(const TilefinchUrl *url, const char *path)
{
    size_t length = strlen(path);
    return youtube_lite_path_length(url) == length
        && memcmp(url->value + url->path_offset, path, length) == 0;
}

/*
 * The form of a YouTube link this provider works from. A link in any shape
 * YouTube serves becomes the https link the watch parser and the routes
 * below accept: http becomes https, one trailing path slash is dropped, and
 * /live/ID and /embed/ID become watch?v=ID with the link's own query and
 * fragment kept.
 * Any other link, or one whose canonical form does not fit, is returned
 * unchanged.
 */
const char *youtube_lite_canonical_url(const char *url, char *output,
                                      size_t capacity)
{
    TilefinchUrl parsed;
    if (url == NULL || !tilefinch_url_parse(url, &parsed)
        || (parsed.scheme != TILEFINCH_URL_SCHEME_HTTPS
            && parsed.scheme != TILEFINCH_URL_SCHEME_HTTP)) return url;
    bool short_host = youtube_host_is(&parsed, "youtu.be");
    if (!short_host && !lite_youtube_host(&parsed)) return url;
    const char *path = parsed.value + parsed.path_offset;
    size_t path_length = youtube_lite_path_length(&parsed);
    size_t prefix = short_host ? 0u
        : path_length > 6u && memcmp(path, "/live/", 6u) == 0 ? 6u
        : path_length > 7u && memcmp(path, "/embed/", 7u) == 0 ? 7u : 0u;
    if (prefix == 0u && parsed.scheme == TILEFINCH_URL_SCHEME_HTTPS
        && path_length == parsed.path_length) return url;
    const char *host = parsed.value + parsed.host_offset;
    /* The query and fragment follow the path in the serialized link. */
    const char *rest = path + parsed.path_length;
    int written = prefix == 0u
        ? snprintf(output, capacity, "https://%.*s%.*s%s",
                   (int) parsed.host_length, host, (int) path_length, path,
                   rest)
        : snprintf(output, capacity, "https://%.*s/watch?v=%.*s%s%.*s%s",
                   (int) parsed.host_length, host,
                   (int) (path_length - prefix), path + prefix,
                   parsed.has_query ? "&" : "",
                   (int) parsed.query_length,
                   parsed.value + parsed.query_offset,
                   parsed.has_fragment
                       ? parsed.value + parsed.fragment_offset - 1u : "");
    return written > 0 && (size_t) written < capacity ? output : url;
}

bool youtube_lite_signin_handoff_url(const char *url)
{
    TilefinchUrl parsed;
    return url != NULL && tilefinch_url_parse(url, &parsed)
        && parsed.scheme == TILEFINCH_URL_SCHEME_HTTPS
        && lite_youtube_host(&parsed) && lite_path_is(&parsed, "/signin");
}

bool youtube_lite_watch_video_id(const char *url,
                                 char output[YOUTUBE_VIDEO_ID_CAPACITY])
{
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    return youtube_watch_url_video_id(
        youtube_lite_canonical_url(url, canonical, sizeof(canonical)), output);
}

bool youtube_lite_watch_playback_url(const char *entry_url, char *output,
                                     size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    const char *watch = youtube_lite_canonical_url(entry_url, canonical, sizeof(canonical));
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (!youtube_watch_url_video_id(watch, id)) return false;
    unsigned seconds = (unsigned) (youtube_watch_url_start_time_us(watch) / UINT64_C(1000000));
    char target[sizeof("https://www.youtube.com/watch?v=&t=4294967295")
        + YOUTUBE_VIDEO_ID_CAPACITY - 1u];
    int length = seconds == 0u
        ? snprintf(target, sizeof(target), "https://www.youtube.com/watch?v=%s", id)
        : snprintf(target, sizeof(target), "https://www.youtube.com/watch?v=%s&t=%u", id, seconds);
    if (length <= 0 || (size_t) length >= sizeof(target)
        || (size_t) length >= capacity) return false;
    memcpy(output, target, (size_t) length + 1u);
    return true;
}

YoutubeLiteRoute youtube_lite_route(const char *url)
{
    if (url == NULL) return YOUTUBE_LITE_ROUTE_NONE;
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    url = youtube_lite_canonical_url(url, canonical, sizeof(canonical));
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    if (youtube_watch_url_video_id(url, video_id))
        return YOUTUBE_LITE_ROUTE_WATCH;
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed)
        || (parsed.scheme != TILEFINCH_URL_SCHEME_HTTPS
            && parsed.scheme != TILEFINCH_URL_SCHEME_HTTP)
        || !lite_youtube_host(&parsed)) return YOUTUBE_LITE_ROUTE_NONE;
    if (parsed.has_query && (parsed.path_length == 0 || lite_path_is(&parsed, "/"))) {
        char chooser[2];
        if (youtube_lite_query_value(url, "tilefinch_channels", chooser, sizeof(chooser))
            && strcmp(chooser, "1") == 0)
            return YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    }
    if (parsed.path_length == 0 || lite_path_is(&parsed, "/")
        || lite_path_is(&parsed, "/feed/subscriptions")
        || lite_path_is(&parsed, "/feed/recommended"))
        return YOUTUBE_LITE_ROUTE_HOME;
    if (lite_path_is(&parsed, "/results"))
        return YOUTUBE_LITE_ROUTE_SEARCH;
    if (lite_path_is(&parsed, "/feed/playlists"))
        return YOUTUBE_LITE_ROUTE_PLAYLISTS;
    if (lite_path_is(&parsed, "/playlist"))
        return YOUTUBE_LITE_ROUTE_PLAYLIST;
    if (lite_path_is(&parsed, "/feed/history"))
        return YOUTUBE_LITE_ROUTE_HISTORY;
    const char *path = parsed.value + parsed.path_offset;
    if ((parsed.path_length > 2u && path[0] == '/' && path[1] == '@')
        || (parsed.path_length > 9u
            && memcmp(path, "/channel/", 9) == 0)
        || (parsed.path_length > 3u && memcmp(path, "/c/", 3) == 0)
        || (parsed.path_length > 6u && memcmp(path, "/user/", 6) == 0))
        return YOUTUBE_LITE_ROUTE_CHANNEL;
    /* Unsupported service paths still belong to our native provider. Never
       fall through to executing the full YouTube application. */
    return YOUTUBE_LITE_ROUTE_HOME;
}

void youtube_lite_accept_cookies(
    BrowserSession *session, const TilefinchRequestContext *context,
    const FetchResult *fetch, const char *fallback_url)
{
    for (size_t i = 0; i < fetch->set_cookie_count; i++) {
        TilefinchRequestContext response = *context;
        response.target_url = fetch_set_cookie_url(fetch, i, fallback_url);
        (void) browser_session_cookie_set_http_context(
            session, &response, fetch->set_cookies[i]);
    }
}

static bool lite_fetch_url(const char *url, YoutubeLiteRoute route,
                           char output[YOUTUBE_LITE_FETCH_URL_CAPACITY])
{
    if (youtube_lite_signin_handoff_url(url)) {
        /* Preserve the single-use handoff parameters, not just its route. */
        if (strlen(url) >= YOUTUBE_LITE_FETCH_URL_CAPACITY) return false;
        strcpy(output, url);
        return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_HOME || route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/");
        return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/feed/playlists"); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_HISTORY) {
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/feed/history"); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        char id[YOUTUBE_ACCOUNT_ID_CAPACITY] = {0};
        if (!youtube_lite_query_value(url, "list", id, sizeof(id)) || !youtube_lite_valid_account_id(id, false)) return false;
        snprintf(output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/playlist?list=%s", id); return true;
    }
    if (route == YOUTUBE_LITE_ROUTE_WATCH) {
        char id[YOUTUBE_VIDEO_ID_CAPACITY];
        if (!youtube_watch_url_video_id(url, id)) return false;
        int length = snprintf(
            output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com/watch?v=%s"
                          "&bpctr=9999999999&has_verified=1", id);
        return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
    }
    if (route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        TilefinchUrl parsed;
        if (!tilefinch_url_parse(url, &parsed)
            || parsed.path_length == 0 || parsed.path_length > 900u)
            return false;
        int length = snprintf(
            output, YOUTUBE_LITE_FETCH_URL_CAPACITY, "https://m.youtube.com%.*s",
            (int) parsed.path_length,
            parsed.value + parsed.path_offset);
        return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
    }
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    char encoded[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    char params[48];
    youtube_lite_search_query(url, query);
    if (!youtube_lite_url_encode(query, encoded, sizeof(encoded)) || !youtube_lite_search_params(url, params)) return false;
    int length = snprintf(
        output, YOUTUBE_LITE_FETCH_URL_CAPACITY,
        "https://m.youtube.com/results?search_query=%s%s%s", encoded,
        params[0] ? "&sp=" : "", params);
    return length >= 0 && length < YOUTUBE_LITE_FETCH_URL_CAPACITY;
}

bool youtube_lite_json_quote(const char *input, char *output,
                            size_t output_size)
{
    if (input == NULL || output == NULL || output_size < 3u) return false;
    size_t used = 0;
    output[used++] = '"';
    for (const unsigned char *at = (const unsigned char *) input;
         *at != '\0'; at++) {
        const char *escaped = NULL;
        if (*at == '"') escaped = "\\\"";
        else if (*at == '\\') escaped = "\\\\";
        else if (*at == '\n') escaped = "\\n";
        else if (*at == '\r') escaped = "\\r";
        else if (*at == '\t') escaped = "\\t";
        if (escaped != NULL) {
            if (used + 2u >= output_size) return false;
            output[used++] = escaped[0];
            output[used++] = escaped[1];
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

static bool lite_decimal_id(const char *value)
{
    return *value != '\0' && value[strspn(value, "0123456789")] == '\0';
}

static void lite_bootstrap_page_id(const char *data, size_t length, size_t at,
                                   YoutubeLiteIdentity *identity)
{
    char value[80];
    if (youtube_lite_json_key_string_at(data, length, at, "DELEGATED_SESSION_ID", value, sizeof(value))) {
        if (lite_decimal_id(value) && strlen(value) < sizeof(identity->page_id)) {
            strcpy(identity->page_id, value);
            identity->page_id_known = true;
        }
    } else if (!identity->page_id_known && youtube_lite_json_key_string_at(data, length, at,
                   "DATASYNC_ID", value, sizeof(value))) {
        char *separator = strstr(value, "||");
        if (separator == NULL) return;
        const bool delegated = lite_decimal_id(separator + 2);
        if (!delegated && separator[2] != '\0') return;
        *separator = '\0';
        if (!lite_decimal_id(value) || (delegated && strlen(value) >= sizeof(identity->page_id)))
            return;
        if (delegated) strcpy(identity->page_id, value);
        identity->page_id_known = true;
    }
}

static bool lite_session_index_at(const char *data, size_t length, size_t at, unsigned *result)
{
    char index[8] = {0};
    if (youtube_lite_json_key_string_at(data, length, at, "SESSION_INDEX", index, sizeof(index))) {
        char *end; unsigned long value = strtoul(index, &end, 10);
        if (end != index && *end == '\0' && value <= 99u) {
            *result = (unsigned) value; return true;
        }
    }
    if (at == 0 || at >= length || data[at - 1u] != '"'
        || length - at <= 15u || memcmp(data + at, "SESSION_INDEX\"", 14u) != 0) return false;
    const char *value = data + at + 14u, *end = data + length;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (value == end || *value++ != ':') return false;
    while (value < end && isspace((unsigned char) *value)) value++;
    unsigned number = 0, digits = 0;
    while (value < end && *value >= '0' && *value <= '9' && digits < 3u) {
        number = number * 10u + (unsigned) (*value++ - '0'); digits++;
    }
    if (digits == 0 || number > 99u || value == end
        || (*value != ',' && *value != '}' && !isspace((unsigned char) *value))) return false;
    *result = number; return true;
}

/* `"LOGGED_IN": true|false` at `at`, the key's first byte. */
static bool lite_logged_in_at(const char *data, size_t length, size_t at,
                              bool *logged_in)
{
    static const char key[] = "LOGGED_IN\"";
    if (at == 0 || at >= length || data[at - 1u] != '"'
        || length - at < sizeof(key) - 1u
        || memcmp(data + at, key, sizeof(key) - 1u) != 0) return false;
    const char *value = data + at + sizeof(key) - 1u, *end = data + length;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (value == end || *value++ != ':') return false;
    while (value < end && isspace((unsigned char) *value)) value++;
    if (end - value >= 4 && memcmp(value, "true", 4u) == 0) {
        *logged_in = true; return true;
    }
    if (end - value >= 5 && memcmp(value, "false", 5u) == 0) {
        *logged_in = false; return true;
    }
    return false;
}

enum { LITE_BOOTSTRAP_SCAN_BYTES = 16u * 1024u };

/*
 * The one reader of a provider bootstrap page's configuration fields, shared
 * by the page load and the feed/account jobs. Resumable: each call examines
 * at most LITE_BOOTSTRAP_SCAN_BYTES positions from *cursor. Every field keeps
 * its first valid value, so the walk stops as soon as everything the caller
 * needs is known -- the API key, client version and visitor id always,
 * SESSION_INDEX when `need_auth_user`, and the client name and LOGGED_IN
 * flag when `account` is given. SESSION_INDEX is still recorded when it is
 * met before the walk ends even if it was not needed. Returns true once the
 * walk is over, at the end of the page or early.
 */
bool youtube_lite_bootstrap_scan_pump(const char *data, size_t length,
    size_t *cursor, bool need_auth_user, YoutubeLiteIdentity *identity,
    YoutubeLiteBootstrapAccount *account, bool channel_switching)
{
    size_t stop = length - *cursor;
    if (stop > LITE_BOOTSTRAP_SCAN_BYTES) stop = LITE_BOOTSTRAP_SCAN_BYTES;
    stop += *cursor;
    for (size_t at = *cursor; at < stop; at++) {
        /* JSON key parsing is deliberately stricter than a substring scan,
           but only a few initial bytes merit that work. On a multi-megabyte
           response this prefilter avoids the key comparisons at essentially
           every ordinary payload byte. */
        char byte = data[at];
        if (byte == 'D' && need_auth_user && channel_switching && identity->page_id[0] == '\0')
            lite_bootstrap_page_id(data, length, at, identity);
        if (byte == 'S' && !identity->auth_user_known)
            identity->auth_user_known = lite_session_index_at(
                data, length, at, &identity->auth_user);
        if (byte == 'I') {
            if (identity->api_key[0] == '\0')
                (void) youtube_lite_json_key_string_at(data, length, at,
                    "INNERTUBE_API_KEY", identity->api_key,
                    sizeof(identity->api_key));
            if (identity->client_version[0] == '\0')
                (void) youtube_lite_json_key_string_at(data, length, at,
                    "INNERTUBE_CONTEXT_CLIENT_VERSION",
                    identity->client_version,
                    sizeof(identity->client_version));
            if (account != NULL && account->client_name[0] == '\0')
                (void) youtube_lite_json_key_string_at(data, length, at,
                    "INNERTUBE_CLIENT_NAME", account->client_name,
                    sizeof(account->client_name));
        }
        if (byte == 'V' && identity->visitor[0] == '\0')
            (void) youtube_lite_json_key_string_at(data, length, at,
                "VISITOR_DATA", identity->visitor, sizeof(identity->visitor));
        if (byte == 'L' && account != NULL && !account->login_known)
            account->login_known = lite_logged_in_at(
                data, length, at, &account->logged_in);
    }
    *cursor = stop;
    return stop == length
        || (identity->api_key[0] != '\0'
            && identity->client_version[0] != '\0'
            && identity->visitor[0] != '\0'
            && (!need_auth_user || identity->auth_user_known)
            && (!need_auth_user || !channel_switching || identity->page_id_known)
            && (account == NULL
                || (account->client_name[0] != '\0'
                    && account->login_known)));
}

bool youtube_lite_identity_valid(const YoutubeLiteIdentity *identity)
{
    return identity != NULL
        && identity->version == YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        && youtube_api_token_safe(identity->api_key, false)
        && youtube_api_token_safe(identity->client_version, true)
        && youtube_header_value_safe(identity->visitor);
}

/* What the cached identity depends on in the jar: the signed-in account
   (the SAPISID identity) and the visitor cookie that VISITOR_DATA names.
   Not the whole jar: the provider and the resolver each rewrite PREF and
   SOCS with their own language, and other sites' cookies change all the
   time, so a whole-jar fingerprint missed on every play on a non-English
   system (review 1109 pass 2, YT-01). Clearing cookies drops the state. */

static uint64_t lite_identity_binding(BrowserSession *session)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    uint64_t login = youtube_lite_session_login_identity(session);
    for (size_t i = 0; i < sizeof(login); i++)
        hash = (hash ^ (unsigned char) (login >> (i * 8u)))
            * UINT64_C(1099511628211);
    const char *origin = "https://m.youtube.com/";
    TilefinchRequestContext context = youtube_lite_supplemental_context(origin, origin);
    context.initiator_url = origin;
    const char *visitor = NULL;
    size_t visitor_length = 0;
    hash = (hash ^ 0xffu) * UINT64_C(1099511628211);
    if (browser_session_cookie_value_context(
            session, &context, "VISITOR_INFO1_LIVE", &visitor,
            &visitor_length) && visitor != NULL) {
        for (size_t i = 0; i < visitor_length; i++)
            hash = (hash ^ (unsigned char) visitor[i])
                * UINT64_C(1099511628211);
    }
    return hash;
}

static bool lite_identity_state_get(
    BrowserSession *session, YoutubeLiteIdentity *identity)
{
    size_t length = 0;
    uint64_t now_ns = tilefinch_platform_monotonic_time_ns();
    return session != NULL
        && browser_session_site_adapter_state_get_bound(
               session, YOUTUBE_LITE_IDENTITY_CACHE_KEY,
               identity, sizeof(*identity), &length, now_ns,
               YOUTUBE_LITE_IDENTITY_CACHE_MAX_AGE_NS,
               lite_identity_binding(session))
        && length == sizeof(*identity);
}

static bool lite_identity_state_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    return session != NULL
        && browser_session_site_adapter_state_put_bound(
            session, YOUTUBE_LITE_IDENTITY_CACHE_KEY,
            identity, sizeof(*identity),
            tilefinch_platform_monotonic_time_ns(),
            lite_identity_binding(session));
}

bool youtube_lite_identity_cache_get(
    BrowserSession *session, YoutubeLiteIdentity *identity)
{
    return lite_identity_state_get(session, identity)
        && youtube_lite_identity_valid(identity);
}

/* A page load reads the identity without the account facts. When the
   cached entry holds the same identity with them, they are kept: the entry
   is bound to the same sign-in and visitor cookies, so they still hold. */
bool youtube_lite_identity_cache_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    if (!youtube_lite_identity_valid(identity)) return false;
    YoutubeLiteIdentity merged = *identity, cached = {0};
    if (!merged.signed_in_mweb && youtube_lite_identity_cache_get(session, &cached)
        && cached.signed_in_mweb
        && strcmp(cached.api_key, merged.api_key) == 0
        && strcmp(cached.client_version, merged.client_version) == 0
        && strcmp(cached.visitor, merged.visitor) == 0
        && (!merged.page_id_known
            || strcmp(cached.page_id, merged.page_id) == 0)
        && (!merged.auth_user_known
            || (cached.auth_user_known
                && cached.auth_user == merged.auth_user))) {
        merged.signed_in_mweb = true;
        merged.auth_user = cached.auth_user;
        merged.auth_user_known = cached.auth_user_known;
        if (!merged.page_id_known) {
            memcpy(merged.page_id, cached.page_id, sizeof(merged.page_id));
            merged.page_id_known = cached.page_id_known;
        }
    }
    return lite_identity_state_put(session, &merged);
}

/* Drops the account facts of the cached identity, keeping the identity. */
void youtube_lite_identity_cache_forget_account(BrowserSession *session)
{
    YoutubeLiteIdentity cached = {0};
    if (!youtube_lite_identity_cache_get(session, &cached) || !cached.signed_in_mweb)
        return;
    cached.signed_in_mweb = false;
    (void) lite_identity_state_put(session, &cached);
}

bool youtube_lite_resolver_identity_get(
    BrowserSession *session, YoutubeLiteResolverIdentity *identity)
{
    if (session == NULL || identity == NULL) return false;
    YoutubeLiteIdentity cached = {0};
    if (!lite_identity_state_get(session, &cached)
        || cached.version != YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        || !youtube_api_token_safe(cached.api_key, false)
        || !youtube_header_value_safe(cached.visitor)) return false;
    snprintf(identity->api_key, sizeof(identity->api_key), "%s",
             cached.api_key);
    snprintf(identity->visitor, sizeof(identity->visitor), "%s",
             cached.visitor);
    return true;
}

static void lite_resolver_identity_cache_put(
    BrowserSession *session, const YoutubeLiteIdentity *identity)
{
    if (session == NULL || identity == NULL
        || !youtube_api_token_safe(identity->api_key, false)
        || !youtube_header_value_safe(identity->visitor)) return;
    (void) lite_identity_state_put(session, identity);
}

typedef enum {
    YOUTUBE_LITE_JOB_PRIMARY = 0,
    YOUTUBE_LITE_JOB_IDENTITY_API_KEY,
    YOUTUBE_LITE_JOB_DECODE,
    YOUTUBE_LITE_JOB_COMMENTS_PANEL,
    YOUTUBE_LITE_JOB_COMMENTS_MARKER,
    YOUTUBE_LITE_JOB_COMMENTS_COMMAND,
    YOUTUBE_LITE_JOB_COMMENTS_TOKEN,
    YOUTUBE_LITE_JOB_PREPARE,
    YOUTUBE_LITE_JOB_SUPPLEMENTAL,
    YOUTUBE_LITE_JOB_BUILD
} YoutubeLiteJobPhase;

typedef struct {
    char endpoint[512];
    char body[8192];
    char extra_headers[1536];
    char cookies[BROWSER_COOKIE_HEADER_CAPACITY];
    TilefinchRequestContext context;
    FetchRequest request;
} YoutubeLiteSupplementalRequest;

typedef struct {
    YoutubeLiteJobPhase phase;
    size_t offset;
    size_t limit;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT];
} YoutubeLiteCommentsScan;

/* Parsed facts only, never a retained HTML/JSON response. Shares the existing
   two-entry, Budget-owned adapter cache and its cookie/portal/expiry rules. */
#define YOUTUBE_LITE_WATCH_CACHE_ADAPTER "youtube-watch-facts-v5"
typedef struct {
    YoutubeLiteWatch watch;
    YoutubeLiteVideo videos[YOUTUBE_LITE_MAXIMUM_RESULTS];
    size_t video_count;
    YoutubeLiteIdentity identity;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT];
    unsigned language;
    bool comments_ready;
    TilefinchDateFormat date_format;
} YoutubeLiteWatchFacts;
_Static_assert(sizeof(YoutubeLiteWatchFacts) <= 28u * 1024u,
               "watch facts including chapters and watch-next must stay within 28 KiB");

struct YoutubeLiteLoadJob {
    Budget *budget;
    BrowserSession *session;
    FetchScheduler *scheduler;
    uint64_t request_id;
    YoutubeLiteRoute route;
    YoutubeLiteJobPhase phase;
    YoutubeLiteLoadStatus status;
    long timeout_ms;
    uint64_t started_us;
    uint64_t request_started_us;
    size_t maximum_source_bytes;
    bool supplemental_requested;
    bool supplemental_fetched;
    /* The link names a next page by its token (tilefinch_token). */
    bool continuation_page;
    bool channel_library;
    bool direct_continuation;
    bool fallback_attempted;
    bool identity_available;
    bool document_taken;
    bool signin_handoff;
    bool signin_headers_accepted;
    bool signin_user_activated, signin_initiator_opaque;
    char signin_origin[BROWSER_ORIGIN_LIMIT];
    bool compact_results;
    bool hide_channel_banners;
    bool watch_facts_reused;
    char url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    unsigned language;
    char supplemental_url[512];
    char error[256];
    FetchResult source;
    size_t primary_source_bytes;
    long primary_status_code;
    char primary_server[64];
    char primary_cf_mitigated[32];
    FetchResult *supplemental;
    char *decoded;
    size_t decoded_length;
    size_t decode_search_offset;
    /* A response without an ytInitialData marker leaves `decoded` NULL with
       nothing left to scan.  Latch the completed attempt so PREPARE cannot
       hand the job back to DECODE forever. */
    bool decode_attempted;
    YoutubePageDataDecoder decoder;
    size_t fact_scan_offset;
    size_t fact_scan_limit;
    YoutubeLiteCommentsScan comments_scan;
    YoutubeLiteIdentity identity;
    uint64_t chooser_login;
    BrowserProviderChannel chooser_target;
    /* Bytes the decode, fact and comments scans have advanced over; the
       build counts its own walk (YoutubeLiteBuildWork.walked_bytes). */
    size_t walked_bytes;
    YoutubeLiteBuildWork *build;
    YoutubeLiteDocument document;
    YoutubeLiteLoadMetrics metrics;
};

/* A transform slice's work in bytes: how far it moved the decode, the fact
   and comments scans and the build's renderer and metadata walk, plus the
   HTML it emitted. Each counter only grows while its owner lives, so the
   difference across a slice counts every step taken in it, however many.
   Every pump bounds each of these, so the largest difference is a
   host-independent size for the largest slice. */
enum { LITE_SLICE_COUNTERS = 2 };

static void lite_slice_counters(const YoutubeLiteLoadJob *job,
                                size_t counters[LITE_SLICE_COUNTERS])
{
    counters[0] = job->walked_bytes;
    counters[1] = job->build != NULL
        ? job->build->walked_bytes + job->build->html.length : 0;
}

static size_t lite_slice_record_work(YoutubeLiteLoadJob *job,
                                   const size_t before[LITE_SLICE_COUNTERS])
{
    size_t after[LITE_SLICE_COUNTERS];
    lite_slice_counters(job, after);
    size_t work = 0;
    for (size_t at = 0; at < LITE_SLICE_COUNTERS; at++)
        if (after[at] > before[at]) work += after[at] - before[at];
    if (work > job->metrics.maximum_transform_slice_bytes)
        job->metrics.maximum_transform_slice_bytes = work;
    return work;
}

static void lite_load_release_unused_primary(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->route == YOUTUBE_LITE_ROUTE_WATCH
        || job->source.data == NULL) return;
    /* Home, search and channel builds consume only the bounded decoded
       initial-data buffer by this point. Keep response diagnostics and the
       logical source-byte metric in the job, but return the often-large raw
       HTML before cooperative HTML emission and DOM construction overlap. */
    fetch_result_destroy(&job->source);
}

TilefinchRequestContext youtube_lite_primary_context(
    const char *page_url, const char *fetch_url)
{
    return (TilefinchRequestContext) {
        .target_url = fetch_url,
        .top_level_url = page_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
}

TilefinchRequestContext youtube_lite_supplemental_context(
    const char *page_url, const char *endpoint)
{
    return (TilefinchRequestContext) {
        .target_url = endpoint,
        .top_level_url = page_url,
        .method = "POST",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
}

BrowserProviderChannel youtube_lite_request_channel(BrowserSession *session,
                                                   const YoutubeLiteIdentity *identity)
{
    BrowserProviderChannel channel = {.auth_user = identity->auth_user};
    if (!session->provider_channel_switching) return channel;
    if (session->provider_channel.login != 0
        && session->provider_channel.login == youtube_lite_session_login_identity(session))
        return session->provider_channel;
    memcpy(channel.page_id, identity->page_id, sizeof(channel.page_id));
    return channel;
}

bool youtube_lite_commit_channel(BrowserSession *session,
                                  const BrowserProviderChannel *channel)
{
    if (session == NULL || !session->provider_channel_switching
        || channel == NULL || channel->login == 0
        || channel->login != youtube_lite_session_login_identity(session)) return false;
    session->provider_channel = *channel;
    browser_session_site_adapter_document_cache_clear(session);
    return true;
}

void youtube_lite_set_channel_switching(BrowserSession *session, bool enabled)
{
    if (session == NULL || session->provider_channel_switching == enabled) return;
    session->provider_channel_switching = enabled;
    session->provider_channel = (BrowserProviderChannel) {0};
    browser_session_site_adapter_state_remove(session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
    browser_session_site_adapter_document_cache_clear(session);
}

static bool lite_prepare_supplemental_request(
    BrowserSession *session, const char *page_url,
    const YoutubeLiteIdentity *cached_identity,
    const char *language, bool comments, const char *prepared_token,
    const BrowserProviderChannel *channel_probe,
    YoutubeLiteSupplementalRequest *prepared)
{
    if (prepared == NULL || language == NULL || language[0] == '\0')
        return false;
    memset(prepared, 0, sizeof(*prepared));
    const YoutubeLiteIdentity *identity = cached_identity;
    if (!youtube_lite_identity_valid(identity)) return false;
    YoutubeLiteRoute route = youtube_lite_route(page_url);
    bool channels = route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    bool private_browse = !comments && route != YOUTUBE_LITE_ROUTE_SEARCH
        && youtube_lite_session_signed_in(session);
    BrowserProviderChannel channel = {0};
    if (private_browse) channel = channel_probe != NULL
        ? *channel_probe : youtube_lite_request_channel(session, identity);
    if (channels && !private_browse) return false;
    char browse_id[YOUTUBE_ACCOUNT_ID_CAPACITY + 4u] = "\"FEhistory\"";
    bool library = private_browse && (channel.login != 0 || channel.page_id[0])
        && (route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS);
    if (library && route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        strcpy(browse_id, "\"FEplaylist_aggregation\"");
    } else if (library) {
        char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
        if (!youtube_lite_query_value(page_url, "list", id, sizeof(id))
            || !youtube_lite_valid_account_id(id, false)) return false;
        int n = snprintf(browse_id, sizeof(browse_id), "\"VL%s\"", id);
        if (n <= 0 || (size_t) n >= sizeof(browse_id)) return false;
    }
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    if (comments) {
        if (prepared_token == NULL || prepared_token[0] == '\0') return false;
        snprintf(token, sizeof(token), "%s", prepared_token);
        char requested_token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (youtube_lite_query_value(
                page_url, "tilefinch_token", requested_token,
                sizeof(requested_token))) {
            snprintf(token, sizeof(token), "%s", requested_token);
        }
    } else if (!youtube_lite_query_value(
                   page_url, "tilefinch_token", token, sizeof(token))
               && route != YOUTUBE_LITE_ROUTE_HISTORY && !channels && !library) {
        return false;
    }
    int endpoint_length = snprintf(
        prepared->endpoint, sizeof(prepared->endpoint),
        "https://m.youtube.com/youtubei/v1/%s?key=%s&prettyPrint=false",
        channels ? "account/accounts_list" : comments ? "next"
            : route == YOUTUBE_LITE_ROUTE_SEARCH ? "search" : "browse", identity->api_key);
    char token_json[YOUTUBE_LITE_CONTINUATION_LIMIT * 2u];
    char visitor_json[2048] = "\"\"";
    if (endpoint_length < 0
        || (size_t) endpoint_length >= sizeof(prepared->endpoint)
        || !youtube_lite_json_quote(token, token_json, sizeof(token_json))
        || (identity->visitor[0] != '\0'
            && !youtube_lite_json_quote(
                identity->visitor, visitor_json,
                sizeof(visitor_json)))) return false;
    /* A history page without a token is the first page of FEhistory. */
    int body_length = snprintf(
        prepared->body, sizeof(prepared->body),
        "{\"context\":{\"client\":{\"clientName\":\"MWEB\","
        "\"clientVersion\":\"%s\",\"hl\":\"%s\",\"gl\":\"US\","
        "\"visitorData\":%s}%s%s%s},\"%s\":%s}",
        identity->client_version, language, visitor_json,
        channel.page_id[0] ? ",\"user\":{\"onBehalfOfUser\":\"" : "",
        channel.page_id, channel.page_id[0] ? "\"}" : "",
        channels ? "requestType" : token[0] != '\0' ? "continuation" : "browseId",
        channels ? "\"ACCOUNTS_LIST_REQUEST_TYPE_CHANNEL_SWITCHER\","
                   "\"callCircumstance\":\"SWITCHING_USERS_FULL\""
            : token[0] != '\0' ? token_json : browse_id);
    int extra_length = snprintf(
        prepared->extra_headers, sizeof(prepared->extra_headers),
        "X-YouTube-Client-Name: 2\n"
        "X-YouTube-Client-Version: %s%s%s",
        identity->client_version,
        identity->visitor[0] == '\0' ? ""
            : "\nX-Goog-Visitor-Id: ",
        identity->visitor[0] == '\0' ? "" : identity->visitor);
    if (body_length < 0
        || (size_t) body_length >= sizeof(prepared->body)
        || extra_length < 0
        || (size_t) extra_length >= sizeof(prepared->extra_headers)) {
        return false;
    }
    prepared->context =
        youtube_lite_supplemental_context(page_url, prepared->endpoint);
    if (private_browse) {
        char authorization[96] = {0};
        prepared->context.initiator_url = "https://m.youtube.com/";
        bool authorized = (identity->auth_user_known || channel.login != 0)
            && youtube_lite_feed_authorization(session,
            &prepared->context, tilefinch_platform_wall_time_ns() / UINT64_C(1000000000),
            authorization, sizeof(authorization));
        int appended = authorized ? snprintf(prepared->extra_headers + extra_length,
            sizeof(prepared->extra_headers) - (size_t) extra_length,
            "\nAuthorization: %s\nX-Origin: https://m.youtube.com\nX-Goog-AuthUser: %u%s%s",
            authorization, channel.auth_user,
            channel.page_id[0] ? "\nX-Goog-PageId: " : "", channel.page_id) : -1;
        youtube_lite_secure_wipe(authorization, sizeof(authorization));
        if (appended < 0 || (size_t) appended >= sizeof(prepared->extra_headers) - (size_t) extra_length)
            return false;
    }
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
        .accept = "application/json",
        .sec_fetch_dest = "empty",
        .sec_fetch_mode = "cors",
        .sec_fetch_site = "same-origin",
        .user_agent = YOUTUBE_LITE_MOBILE_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = prepared->endpoint,
        .initiator_url = "https://m.youtube.com/",
        .redirect_same_origin_only = true,
        .cookie_session = session,
        .cookie_context = &prepared->context
    };
    return true;
}

static void lite_load_job_fail(YoutubeLiteLoadJob *job,
                               const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static void lite_load_job_fail(YoutubeLiteLoadJob *job,
                               const char *format, ...)
{
    if (job == NULL) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(job->error, sizeof(job->error), format, arguments);
    va_end(arguments);
    job->status = YOUTUBE_LITE_LOAD_FAILED;
}

static void lite_load_after_identity(YoutubeLiteLoadJob *job)
{
    job->identity_available = youtube_lite_identity_valid(&job->identity);
    if (job->identity_available) {
        (void) youtube_lite_identity_cache_put(job->session, &job->identity);
    } else {
        /* The resolver only requires the API key and optional visitor id;
           retain that useful subset without rescanning the response. */
        lite_resolver_identity_cache_put(job->session, &job->identity);
    }
    bool search_continuation =
        job->route != YOUTUBE_LITE_ROUTE_WATCH
        && job->supplemental_requested;
    job->phase = (job->route != YOUTUBE_LITE_ROUTE_HOME
                   || youtube_lite_topics_requested(job->url))
            && !search_continuation
        ? YOUTUBE_LITE_JOB_DECODE : YOUTUBE_LITE_JOB_PREPARE;
    job->fact_scan_offset = 0;
    job->fact_scan_limit = 0;
}

static bool lite_load_identity_pump(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->source.data == NULL) return false;
    if (job->phase != YOUTUBE_LITE_JOB_IDENTITY_API_KEY) return false;
    size_t start = job->fact_scan_offset;
    /* Search and watch pages do not need the account index to proceed. */
    bool done = youtube_lite_bootstrap_scan_pump(job->source.data, job->source.length,
        &job->fact_scan_offset,
        job->route != YOUTUBE_LITE_ROUTE_SEARCH
            && job->route != YOUTUBE_LITE_ROUTE_WATCH,
        &job->identity, NULL, job->session->provider_channel_switching);
    job->walked_bytes += job->fact_scan_offset - start;
    if (done) lite_load_after_identity(job);
    return true;
}

static void lite_load_after_decode(YoutubeLiteLoadJob *job)
{
    job->fact_scan_offset = 0;
    job->fact_scan_limit = job->decoded_length;
    job->comments_scan = (YoutubeLiteCommentsScan) {
        .phase = YOUTUBE_LITE_JOB_COMMENTS_PANEL,
        .limit = job->decoded_length
    };
    job->phase = job->supplemental_requested
            && job->route == YOUTUBE_LITE_ROUTE_WATCH
            && job->decoded != NULL
        ? YOUTUBE_LITE_JOB_COMMENTS_PANEL : YOUTUBE_LITE_JOB_PREPARE;
}

static bool lite_comments_scan_pump(
    const char *decoded, size_t decoded_length, YoutubeLiteCommentsScan *scan)
{
    enum {
        COMMENTS_COMMAND_WINDOW = 256u * 1024u,
        COMMENTS_TOKEN_WINDOW = 16u * 1024u
    };
    if (scan == NULL || decoded == NULL) return false;
    YoutubeLiteScanStatus status = YOUTUBE_LITE_SCAN_EXHAUSTED;
    size_t found = 0;
    switch (scan->phase) {
    case YOUTUBE_LITE_JOB_COMMENTS_PANEL:
        status = youtube_lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "\"engagementPanels\"", &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_MARKER;
            scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_MARKER:
        status = youtube_lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "engagement-panel-comments-section",
            &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_COMMAND;
            scan->limit = scan->offset
                    > SIZE_MAX - COMMENTS_COMMAND_WINDOW
                ? decoded_length
                : scan->offset + COMMENTS_COMMAND_WINDOW;
            if (scan->limit > decoded_length)
                scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_COMMAND:
        status = youtube_lite_bytes_scan_pump(
            decoded, decoded_length, scan->limit,
            "\"continuationCommand\"",
            &scan->offset, &found);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_COMMENTS_TOKEN;
            scan->limit = scan->offset
                    > SIZE_MAX - COMMENTS_TOKEN_WINDOW
                ? decoded_length
                : scan->offset + COMMENTS_TOKEN_WINDOW;
            if (scan->limit > decoded_length)
                scan->limit = decoded_length;
        }
        break;
    case YOUTUBE_LITE_JOB_COMMENTS_TOKEN:
        status = youtube_lite_json_key_string_scan_pump(
            decoded, decoded_length, scan->limit,
            "token", &scan->offset, scan->token, sizeof(scan->token));
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            scan->phase = YOUTUBE_LITE_JOB_PREPARE;
        }
        break;
    default:
        return false;
    }
    if (status == YOUTUBE_LITE_SCAN_EXHAUSTED)
        scan->phase = YOUTUBE_LITE_JOB_PREPARE;
    return true;
}

static bool lite_load_comments_scan_pump(YoutubeLiteLoadJob *job)
{
    size_t offset = job->comments_scan.offset;
    bool advanced = lite_comments_scan_pump(
        job->decoded, job->decoded_length, &job->comments_scan);
    if (job->comments_scan.offset > offset)
        job->walked_bytes += job->comments_scan.offset - offset;
    return advanced;
}

static bool lite_load_decode_pump(YoutubeLiteLoadJob *job)
{
    enum { TRANSFORM_BYTES_PER_PUMP = 16u * 1024u };
    if (job == NULL || job->source.data == NULL) return false;
    const char *source = job->source.data;
    size_t length = job->source.length;
    if (job->decoded == NULL) {
        size_t from = job->decode_search_offset;
        size_t stop = length - from > TRANSFORM_BYTES_PER_PUMP
            ? from + TRANSFORM_BYTES_PER_PUMP : length;
        YoutubePageDataSite site;
        bool found = youtube_lite_page_data_find(source, length, &from, stop,
            YOUTUBE_PAGE_DATA_INITIAL, &site);
        job->walked_bytes += from - job->decode_search_offset;
        job->decode_search_offset = from;
        if (!found) {
            if (stop == length) {
                job->decode_attempted = true;
                lite_load_after_decode(job);
            }
            return true;
        }
        size_t capacity = youtube_lite_page_data_capacity(&site, length);
        job->decoded = budget_malloc_category(
            job->budget, BUDGET_CATEGORY_RESOURCE, capacity);
        if (job->decoded == NULL) return false;
        youtube_lite_page_data_decoder_init(&job->decoder, &site);
    }
    size_t input = job->decoder.input;
    size_t stop = length - input > TRANSFORM_BYTES_PER_PUMP
        ? input + TRANSFORM_BYTES_PER_PUMP : length;
    YoutubePageDataStatus status = youtube_lite_page_data_decode(
        &job->decoder, source, length, stop, job->decoded,
        youtube_lite_page_data_capacity(&job->decoder.site, length),
        &job->decoded_length);
    job->walked_bytes += job->decoder.input - input;
    if (status == YOUTUBE_PAGE_DATA_FAILED) return false;
    if (status == YOUTUBE_PAGE_DATA_DONE) {
        /* The buffer was sized to the rest of the page; the decoded JSON is
           smaller (the mobile carrier is a hex-escaped string). Nothing
           points into it yet, so give the difference back. */
        char *trimmed = job->decoded_length < SIZE_MAX
            ? budget_realloc_category(
                  job->budget, BUDGET_CATEGORY_RESOURCE, job->decoded,
                  job->decoded_length + 1u)
            : NULL;
        if (trimmed != NULL) job->decoded = trimmed;
        job->decode_attempted = true;
        lite_load_after_decode(job);
    }
    return true;
}

static long lite_load_remaining_timeout_ms(const YoutubeLiteLoadJob *job)
{
    long remaining_ms = job->timeout_ms;
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    if (now_us < job->started_us) return remaining_ms;
    uint64_t elapsed_ms = (now_us - job->started_us) / UINT64_C(1000);
    if (elapsed_ms >= (uint64_t) job->timeout_ms) return 0;
    return remaining_ms - (long) elapsed_ms;
}

static TilefinchRequestContext lite_load_primary_context(const YoutubeLiteLoadJob *job)
{
    TilefinchRequestContext context = youtube_lite_primary_context(job->url, job->fetch_url);
    if (job->signin_handoff) {
        context.initiator_url = job->signin_origin[0] != '\0' ? job->signin_origin : NULL;
        context.top_level_url = context.initiator_url != NULL ? context.initiator_url : job->url;
        context.initiator_opaque = job->signin_initiator_opaque;
        context.user_activated = job->signin_user_activated;
    }
    return context;
}

static bool lite_signin_headers(void *opaque, const FetchResult *metadata)
{
    YoutubeLiteLoadJob *job = opaque;
    TilefinchUrl final;
    const char *url = metadata->effective_url[0] != '\0'
        ? metadata->effective_url : job->fetch_url;
    /* Cookie effects obey ordinary response authority even when a further
       account step prevents completion. Receipt still is not authentication. */
    TilefinchRequestContext context = lite_load_primary_context(job);
    youtube_lite_accept_cookies(job->session, &context, metadata, job->fetch_url);
    job->metrics.handoff_http_status = metadata->status_code;
    job->metrics.handoff_service_origin = tilefinch_url_parse(url, &final)
        && final.scheme == TILEFINCH_URL_SCHEME_HTTPS && lite_youtube_host(&final);
    if (metadata->status_code >= 200 && metadata->status_code < 300
        && job->metrics.handoff_service_origin) {
        job->signin_headers_accepted = true;
    }
    /* A header receipt is not authentication. The native feed verifies it.
       Never retain or execute the redirected full application body. */
    return false;
}

static bool lite_signin_body(void *opaque, const unsigned char *data, size_t length)
{
    (void) opaque; (void) data; (void) length;
    return false; /* Header-only contract even if a transport misorders delivery. */
}

static bool lite_load_enqueue_primary(YoutubeLiteLoadJob *job)
{
    TilefinchRequestContext context =
        lite_load_primary_context(job);
    char cookies[BROWSER_COOKIE_HEADER_CAPACITY] = {0};
    (void) browser_session_cookie_header_context(
        job->session, &context, cookies, sizeof(cookies));
    FetchRequest request = {
        .method = "GET",
        .cache_mode = job->signin_handoff ? FETCH_CACHE_NO_STORE : FETCH_CACHE_DEFAULT,
        .cookie = cookies,
        .accept = "text/html,application/xhtml+xml,application/xml;q=0.9,"
                  "*/*;q=0.8",
        .sec_fetch_dest = "document",
        .sec_fetch_mode = "navigate",
        .sec_fetch_site = job->signin_handoff ? tilefinch_request_fetch_site(&context) : "none",
        .sec_fetch_user = context.user_activated,
        .upgrade_insecure_requests = true,
        .user_agent = YOUTUBE_LITE_MOBILE_UA,
        .credentials = FETCH_CREDENTIALS_INCLUDE,
        .credential_origin = job->fetch_url,
        .initiator_url = job->signin_handoff ? context.initiator_url : job->fetch_url,
        .cookie_session = job->session,
        .cookie_context = &context
    };
    long remaining_ms = lite_load_remaining_timeout_ms(job);
    if (remaining_ms <= 0) return false;
    uint64_t request_started_us = tilefinch_platform_monotonic_time_us();
    FetchStreamOptions stream = {
        .on_headers = lite_signin_headers, .on_body = lite_signin_body, .opaque = job};
    job->request_id = job->signin_handoff
        ? fetch_scheduler_enqueue_stream(job->scheduler, job->fetch_url, &request,
            64u * 1024u, remaining_ms, &stream)
        : fetch_scheduler_enqueue(job->scheduler, job->fetch_url, &request,
            job->maximum_source_bytes, remaining_ms);
    if (job->request_id == 0) return false;
    job->request_started_us = request_started_us;
    job->phase = YOUTUBE_LITE_JOB_PRIMARY;
    job->metrics.requests_started++;
    return true;
}

static bool lite_load_enqueue_supplemental(YoutubeLiteLoadJob *job);

static bool lite_document_cacheable(
    YoutubeLiteRoute route, const char *url)
{
    if (route == YOUTUBE_LITE_ROUTE_HOME) return true;
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    return route == YOUTUBE_LITE_ROUTE_SEARCH
        && !youtube_lite_query_value(
            url, "tilefinch_token", token, sizeof(token));
}

static uint32_t lite_document_cache_variant(const YoutubeLiteLoadJob *job)
{
    /* Controls and provider metadata can be in different languages. */
    return (uint32_t)job->compact_results | (job->language << 8u)
        | (tilefinch_ui_translation_bound_language() << 1u);
}

static void lite_apply_preference_cookies(YoutubeLiteLoadJob *job)
{
    if (job == NULL || job->session == NULL || job->fetch_url[0] == '\0')
        return;
    char preference_cookie[64];
    int preference_length = snprintf(
        preference_cookie, sizeof(preference_cookie),
        "PREF=hl=%s&tz=UTC; Domain=.youtube.com; Path=/", youtube_lite_language_code(job->language));
    if (preference_length > 0
        && (size_t) preference_length < sizeof(preference_cookie)) {
        (void) browser_session_cookie_set(
            job->session, job->fetch_url, preference_cookie);
    }
    (void) browser_session_cookie_set(
        job->session, job->fetch_url,
        "SOCS=CAI; Domain=.youtube.com; Path=/; Secure");
}

static bool lite_document_cache_get(YoutubeLiteLoadJob *job)
{
    if (job == NULL
        || !lite_document_cacheable(job->route, job->url)) return false;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority =
        youtube_lite_primary_context(job->url, job->fetch_url);
    if (!browser_session_site_adapter_document_cache_get(
            job->session, YOUTUBE_LITE_DOCUMENT_CACHE_ADAPTER, job->url,
            lite_document_cache_variant(job),
            &authority,
            tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.data == NULL || cached.length == 0
        || cached.length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || cached.length == SIZE_MAX) return false;
    char *html = budget_malloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, cached.length + 1u);
    if (html == NULL) return false;
    memcpy(html, cached.data, cached.length);
    html[cached.length] = '\0';
    job->document = (YoutubeLiteDocument) {
        .budget = job->budget,
        .html = html,
        .html_length = cached.length,
        .source_bytes = cached.source_bytes,
        .result_count = cached.result_count,
        .route = job->route,
        .status_code = cached.status_code
    };
    snprintf(job->document.server, sizeof(job->document.server), "%s",
             cached.server == NULL ? "" : cached.server);
    snprintf(
        job->document.cf_mitigated, sizeof(job->document.cf_mitigated),
        "%s", cached.cf_mitigated == NULL ? "" : cached.cf_mitigated);
    job->metrics.document_cache_hits++;
    job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
    return true;
}

static void lite_document_cache_store(YoutubeLiteLoadJob *job)
{
    if (job != NULL && job->document.playlist != NULL) {
        TilefinchRequestContext authority = youtube_lite_primary_context(job->url, job->fetch_url);
        (void) browser_session_site_adapter_document_cache_put(job->session,
            YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER, job->url, 0, &authority,
            (const char *) job->document.playlist, sizeof(*job->document.playlist),
            job->document.source_bytes, job->document.result_count,
            job->document.status_code, job->document.server, job->document.cf_mitigated,
            tilefinch_platform_monotonic_time_ns());
    }
    if (job == NULL || job->document.html == NULL
        || !lite_document_cacheable(job->route, job->url)) return;
    /* A provider response may refresh PREF/SOCS attributes. Normalize them to
       the exact state the next provider request establishes before binding
       the cached document to the cookie jar, otherwise a harmless expiry
       change makes the new entry miss immediately. */
    lite_apply_preference_cookies(job);
    TilefinchRequestContext authority =
        youtube_lite_primary_context(job->url, job->fetch_url);
    if (browser_session_site_adapter_document_cache_put(
            job->session, YOUTUBE_LITE_DOCUMENT_CACHE_ADAPTER, job->url,
            lite_document_cache_variant(job),
            &authority,
            job->document.html, job->document.html_length,
            job->document.source_bytes, job->document.result_count,
            job->document.status_code, job->document.server,
            job->document.cf_mitigated,
            tilefinch_platform_monotonic_time_ns())) {
        job->metrics.document_cache_stores++;
    }
}

bool youtube_lite_playlist_selection(const char *url, size_t *index, bool *all)
{
    char value[16];
    if (!index || !all || !youtube_watch_url_supported(url)
        || !youtube_lite_query_value(url, "tilefinch_queue", value, sizeof(value))) return false;
    *all = strcmp(value, "all") == 0;
    *index = 0;
    if (*all) return true;
    char *end; unsigned long n = strtoul(value, &end, 10);
    if (!value[0] || *end || n >= YOUTUBE_LITE_MAXIMUM_RESULTS) return false;
    *index = n;
    return true;
}

bool youtube_lite_playlist_root_url(const char *url, char *output, size_t capacity)
{
    char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
    if (!output || !capacity || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST
        || !youtube_lite_query_value(url, "list", id, sizeof(id)) || !youtube_lite_valid_account_id(id, false)) return false;
    int n = snprintf(output, capacity, "https://www.youtube.com/playlist?list=%s", id);
    return n > 0 && (size_t) n < capacity;
}

bool youtube_lite_copy_playlist(BrowserSession *session, const char *url, YoutubePlaylistPage *page)
{
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    if (!session || !page || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST
        || !lite_fetch_url(url, YOUTUBE_LITE_ROUTE_PLAYLIST, fetch_url)) return false;
    TilefinchRequestContext authority = youtube_lite_primary_context(url, fetch_url);
    BrowserSiteAdapterDocumentCacheView cached = {0};
    if (!browser_session_site_adapter_document_cache_get(session, YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER,
            url, 0, &authority, tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(*page)) return false;
    memcpy(page, cached.data, sizeof(*page));
    return page->count <= YOUTUBE_LITE_MAXIMUM_RESULTS;
}

void youtube_lite_forget_playlist_page(BrowserSession *session, const char *url)
{
    if (session == NULL || youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_PLAYLIST) return;
    /* Playlist routes never enter the document cache (see
       lite_document_cacheable), so their facts are the only entry. */
    browser_session_site_adapter_document_cache_remove(session, YOUTUBE_LITE_PLAYLIST_CACHE_ADAPTER, url);
}

/* This video's cached watch page facts, owned by the cache, or NULL. */
static const YoutubeLiteWatchFacts *lite_watch_facts_find(
    BrowserSession *session, const char *url)
{
    char fetch_url[YOUTUBE_LITE_FETCH_URL_CAPACITY];
    if (session == NULL
        || !lite_fetch_url(url, YOUTUBE_LITE_ROUTE_WATCH, fetch_url)) return NULL;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority = youtube_lite_primary_context(url, fetch_url);
    if (!browser_session_site_adapter_document_cache_get(session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, fetch_url, 0, &authority,
            tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(YoutubeLiteWatchFacts)) return NULL;
    const YoutubeLiteWatchFacts *facts = (const void *) cached.data;
    return facts->language == youtube_lite_metadata_language(session) ? facts : NULL;
}

bool youtube_lite_copy_suggestions(BrowserSession *session, const char *url,
                                  YoutubePlaylistPage *page)
{
    const YoutubeLiteWatchFacts *facts = lite_watch_facts_find(session, url);
    memset(page, 0, sizeof(*page));
    if (facts == NULL) return false;
    youtube_lite_queue_video(page, &facts->watch.video);
    for (size_t i = 0; i < facts->video_count && i < YOUTUBE_LITE_MAXIMUM_RESULTS
             && page->count < YOUTUBE_LITE_MAXIMUM_RESULTS; i++) {
        const YoutubeLiteVideo *video = &facts->videos[i];
        if (!video->playlist && !video->unplayable
            && video->broadcast != YOUTUBE_LITE_BROADCAST_UPCOMING)
            youtube_lite_queue_video(page, video);
    }
    return page->count > 1u;
}

size_t youtube_lite_copy_chapters(BrowserSession *session, const char *url,
                                 MediaChapter *chapters, size_t capacity)
{
    const YoutubeLiteWatchFacts *facts = lite_watch_facts_find(session, url);
    if (facts == NULL || chapters == NULL) return 0;
    size_t count = facts->watch.chapter_count;
    if (count > MEDIA_CHAPTER_LIMIT) return 0;
    if (count > capacity) count = capacity;
    memcpy(chapters, facts->watch.chapters, count * sizeof(*chapters));
    return count;
}

static bool lite_watch_facts_get(YoutubeLiteLoadJob *job)
{
    /* Normal details emits the same bounded watch facts and watch-next
       entries as the original build. Back must not fetch the raw watch
       response again merely to return from a disclosure. */
    if (job->route != YOUTUBE_LITE_ROUTE_WATCH) return false;
    BrowserSiteAdapterDocumentCacheView cached = {0};
    TilefinchRequestContext authority =
        youtube_lite_primary_context(job->url, job->fetch_url);
    if (!browser_session_site_adapter_document_cache_get(
            job->session, YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url,
            0, &authority, tilefinch_platform_monotonic_time_ns(),
            YOUTUBE_LITE_DOCUMENT_CACHE_MAX_AGE_NS, &cached)
        || cached.length != sizeof(YoutubeLiteWatchFacts)
        || cached.source_bytes > job->maximum_source_bytes) return false;
    const YoutubeLiteWatchFacts *facts = (const void *) cached.data;
    if (facts->video_count > YOUTUBE_LITE_MAXIMUM_RESULTS
        || facts->language != job->language
        || facts->date_format != tilefinch_platform_preferred_date_format()
        || (job->supplemental_requested && !facts->comments_ready)) return false;
    job->build = youtube_lite_build_work_create(job->budget, job->url, NULL, 0,
        cached.source_bytes, NULL, 0, NULL, 0, job->compact_results, true,
        job->error, sizeof(job->error));
    if (job->build == NULL) {
        job->error[0] = '\0';
        return false;
    }
    job->build->watch = facts->watch;
    job->build->signed_in = youtube_lite_session_signed_in(job->session);
    job->build->html.channel_switching = job->session->provider_channel_switching;
    if (!job->build->description_requested) {
        memcpy(job->build->videos, facts->videos, sizeof(facts->videos));
        job->build->video_count = facts->video_count;
    }
    job->identity = facts->identity;
    job->identity_available = youtube_lite_identity_valid(&job->identity);
    memcpy(job->comments_scan.token, facts->token, sizeof(facts->token));
    job->primary_source_bytes = cached.source_bytes;
    job->primary_status_code = cached.status_code;
    snprintf(job->primary_server, sizeof(job->primary_server), "%s", cached.server);
    snprintf(job->primary_cf_mitigated, sizeof(job->primary_cf_mitigated),
             "%s", cached.cf_mitigated);
    job->watch_facts_reused = true;
    job->metrics.document_cache_hits++;
    job->phase = job->supplemental_requested
        ? YOUTUBE_LITE_JOB_PREPARE : YOUTUBE_LITE_JOB_BUILD;
    youtube_lite_build_begin_emission(job->build);
    return true;
}

static void lite_watch_facts_store(YoutubeLiteLoadJob *job)
{
    if (job->route != YOUTUBE_LITE_ROUTE_WATCH || job->watch_facts_reused
        || job->build == NULL || job->build->description_requested
        || !job->build->watch_details_found
        || job->primary_status_code < 200 || job->primary_status_code >= 300
        || job->primary_cf_mitigated[0] != '\0') return;
    YoutubeLiteWatchFacts *facts = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*facts));
    if (facts == NULL) return; /* Optional reuse must never prevent opening. */
    facts->watch = job->build->watch;
    facts->video_count = job->build->video_count;
    memcpy(facts->videos, job->build->videos,
           facts->video_count * sizeof(facts->videos[0]));
    facts->identity = job->identity;
    facts->date_format = tilefinch_platform_preferred_date_format();
    facts->comments_ready = job->comments_scan.phase == YOUTUBE_LITE_JOB_PREPARE;
    memcpy(facts->token, job->comments_scan.token, sizeof(facts->token));
    facts->language = job->language;
    lite_apply_preference_cookies(job);
    TilefinchRequestContext authority = youtube_lite_primary_context(job->url, job->fetch_url);
    if (browser_session_site_adapter_document_cache_put(job->session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url, 0, &authority,
            facts, sizeof(*facts), job->primary_source_bytes, facts->video_count,
            job->primary_status_code, job->primary_server, job->primary_cf_mitigated,
            tilefinch_platform_monotonic_time_ns()))
        job->metrics.document_cache_stores++;
    budget_free(job->budget, facts);
}

#include "youtube_channel_picker.inc"

YoutubeLiteLoadJob *youtube_lite_load_begin_navigation(
    Budget *budget, BrowserSession *session, const char *url,
    bool compact_results, bool hide_channel_banners,
    size_t maximum_source_bytes, long timeout_ms,
    const char *initiator, bool user_activated, char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    YoutubeLiteRoute route = youtube_lite_route(url);
    if (budget == NULL || session == NULL || url == NULL
        || route == YOUTUBE_LITE_ROUTE_NONE || maximum_source_bytes == 0
        || timeout_ms <= 0
        || strlen(url) >= TILEFINCH_URL_SERIALIZED_LIMIT) {
        youtube_error(error, error_size, "invalid YouTube lite load");
        return NULL;
    }
    if (maximum_source_bytes > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES)
        maximum_source_bytes = YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES;
    YoutubeLiteLoadJob *job = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*job));
    if (job == NULL) {
        youtube_error(error, error_size,
                   "YouTube lightweight load exceeded its memory bound");
        return NULL;
    }
    job->budget = budget;
    job->session = session;
    job->route = route;
    job->phase = YOUTUBE_LITE_JOB_PRIMARY;
    job->status = YOUTUBE_LITE_LOAD_PENDING;
    job->timeout_ms = timeout_ms;
    job->maximum_source_bytes = maximum_source_bytes;
    job->compact_results = compact_results;
    job->hide_channel_banners = hide_channel_banners;
    job->started_us = tilefinch_platform_monotonic_time_us();
    job->source.budget = budget;
    job->signin_handoff = youtube_lite_signin_handoff_url(url);
    if (job->signin_handoff) {
        job->signin_user_activated = user_activated;
        job->signin_initiator_opaque = initiator != NULL && initiator[0] != '\0'
            && !tilefinch_url_origin(initiator, job->signin_origin, sizeof(job->signin_origin));
    }
    /* Everything after this works from the canonical link. */
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    snprintf(job->url, sizeof(job->url), "%s",
             youtube_lite_canonical_url(url, canonical, sizeof(canonical)));
    url = job->url;
    job->language = youtube_lite_metadata_language(session);
    if (route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS) {
        job->chooser_login = youtube_lite_session_login_identity(session);
        if (!session->provider_channel_switching) {
            /* Still handle a saved/stale picker URL natively, without
               requesting the channel list or restoring its selection. */
            (void) lite_channels_document(job, NULL, NULL);
            return job;
        }
        if (!job->chooser_login || !lite_channel_pick(job, initiator, user_activated)) {
            (void) lite_channels_document(job, NULL, !job->chooser_login
                ? "{{Sign in to use this action.}}"
                : "{{Not confirmed. Select again to retry.}}");
            return job;
        }
    }
    if (!youtube_lite_navigation_requires_network(url)
        || (route == YOUTUBE_LITE_ROUTE_HISTORY && !youtube_lite_session_signed_in(session))) {
        /* The search form is local. Optional discovery gets a separate idle
           job after first paint; it must not delay entering a query. A
           signed-out history page only points to sign-in. */
        if (!youtube_lite_build_document_with_comments_decoded(
                budget, url, NULL, 0, NULL, 0,
                &job->document, error, error_size, NULL, 0,
                youtube_lite_session_signed_in(session), session->provider_channel_switching)) {
            youtube_lite_load_destroy(job);
            return NULL;
        }
        job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        return job;
    }
    if (!lite_fetch_url(url, route, job->fetch_url)) {
        youtube_error(error, error_size, "invalid YouTube search query");
        youtube_lite_load_destroy(job);
        return NULL;
    }
    if (session->provider_channel_switching &&
        (route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)) {
        YoutubeLiteIdentity cached = {0};
        (void) youtube_lite_identity_cache_get(session, &cached);
        BrowserProviderChannel scope = youtube_lite_request_channel(session, &cached);
        job->channel_library = scope.login != 0 || scope.page_id[0] != '\0';
        /* The unscoped HTML landing page could be the default channel's
           library. Fetch only bootstrap facts and use a scoped browse. */
        if (job->channel_library) strcpy(job->fetch_url, "https://m.youtube.com/");
    }
    if (!job->signin_handoff && route != YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
        lite_apply_preference_cookies(job);
    job->supplemental_requested =
        route == YOUTUBE_LITE_ROUTE_WATCH
        && youtube_lite_comments_view_requested(url);
    char search_token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    /* History is read from the signed browse API, never the page: the
       page supplies the identity and account index that sign the request. */
    job->supplemental_requested =
        job->supplemental_requested || route == YOUTUBE_LITE_ROUTE_HISTORY
        || route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS || job->channel_library ||
        ((route == YOUTUBE_LITE_ROUTE_SEARCH || route == YOUTUBE_LITE_ROUTE_CHANNEL
            || route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
         && youtube_lite_query_value(
             url, "tilefinch_token", search_token, sizeof(search_token)));
    char token_probe[2];
    job->continuation_page =
        job->channel_library || ((route == YOUTUBE_LITE_ROUTE_SEARCH || route == YOUTUBE_LITE_ROUTE_CHANNEL
            || route == YOUTUBE_LITE_ROUTE_PLAYLIST || route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
        && youtube_lite_query_value_bounded(url, "tilefinch_token", token_probe,
                                    sizeof(token_probe), true)
        && token_probe[0] != '\0');
    if (!job->signin_handoff && lite_document_cache_get(job)) return job;
    bool reused_watch = !job->signin_handoff && lite_watch_facts_get(job);
    if (reused_watch && !job->supplemental_requested) return job;
    size_t reservation = maximum_source_bytes;
    if (reservation < LITE_SUPPLEMENTAL_LIMIT(route))
        reservation = LITE_SUPPLEMENTAL_LIMIT(route);
    char scheduler_error[96] = {0};
    job->scheduler = fetch_scheduler_create_ex(
        budget, 1, reservation, scheduler_error, sizeof(scheduler_error));
    if (job->scheduler == NULL) {
        char detail[160];
        snprintf(detail, sizeof(detail), "YouTube network startup failed: %s",
                 scheduler_error[0] == '\0'
                     ? "scheduler unavailable" : scheduler_error);
        youtube_error(error, error_size, "%s", detail);
        youtube_lite_load_destroy(job);
        return NULL;
    }
    /* HTML/API parsing, identity caching and supplemental-request policy stay
       in the cooperative provider job. On PSP only the already-authorized
       hop's DNS/TLS/body production moves to the bounded transport worker. */
    (void) fetch_scheduler_enable_background_transport(
        job->scheduler, true);
    if (reused_watch) {
        /* Use the existing one-retry recovery if a cached continuation has
           expired. A missing token still renders the ordinary empty state. */
        job->direct_continuation = true;
        return job;
    }
    /* Retry from the picker itself should refresh the bootstrap, not
       immediately repeat the request with the same cached configuration.
       A row selection still uses the exact scope it was offered under. */
    bool retry_picker = route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS &&
        !job->chooser_target.login && initiator &&
        youtube_lite_route(initiator) == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS;
    bool can_skip_primary = !retry_picker &&
        route != YOUTUBE_LITE_ROUTE_WATCH && job->supplemental_requested
        && youtube_lite_identity_cache_get(session, &job->identity);
    if (can_skip_primary) {
        job->identity_available = true;
        job->direct_continuation = true;
        if (lite_load_enqueue_supplemental(job)) {
            job->phase = YOUTUBE_LITE_JOB_SUPPLEMENTAL;
            return job;
        }
        browser_session_site_adapter_state_remove(
            session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
        job->identity_available = false;
        job->direct_continuation = false;
    }
    if (!lite_load_enqueue_primary(job)) {
        char detail[160];
        snprintf(
            detail, sizeof(detail), "YouTube request could not start: %s",
            fetch_scheduler_last_error(job->scheduler));
        youtube_error(error, error_size, "%s", detail);
        youtube_lite_load_destroy(job);
        return NULL;
    }
    return job;
}

YoutubeLiteLoadJob *youtube_lite_load_begin_configured(
    Budget *budget, BrowserSession *session, const char *url,
    bool compact_results, size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size)
{
    return youtube_lite_load_begin_navigation(budget, session, url, compact_results,
        false, maximum_source_bytes, timeout_ms, NULL, false, error, error_size);
}

YoutubeLiteLoadJob *youtube_lite_load_begin(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size)
{
    return youtube_lite_load_begin_configured(
        budget, session, url, false, maximum_source_bytes, timeout_ms,
        error, error_size);
}

static void lite_metrics_add_pump(
    YoutubeLiteLoadMetrics *metrics, const FetchPumpMetrics *pump)
{
    metrics->network_pumps++;
    metrics->body_bytes += pump->body_bytes;
    metrics->body_callbacks += pump->body_callbacks;
    metrics->network_us += pump->elapsed_us;
    if (pump->peak_buffered_bytes > metrics->peak_buffered_bytes)
        metrics->peak_buffered_bytes = pump->peak_buffered_bytes;
    if (pump->elapsed_us > metrics->maximum_pump_us)
        metrics->maximum_pump_us = pump->elapsed_us;
    if (pump->quota_yielded) metrics->quota_yields++;
}

static uint64_t lite_elapsed_part(uint64_t end, uint64_t start)
{
    return end >= start ? end - start : 0;
}

static void lite_metrics_add_transport(
    YoutubeLiteLoadMetrics *metrics, const FetchResult *result,
    uint64_t request_wall_us)
{
    if (metrics == NULL || result == NULL) return;
    metrics->request_wall_us += request_wall_us;
    if (result->tls_connection_reuse_known
        && result->tls_connection_reused) {
        metrics->reused_connections++;
    }
    const FetchTransportTiming *timing = &result->transport_timing;
    if (!timing->measured) return;
    uint64_t transport_ready_us = timing->connect_us;
    if (timing->appconnect_us > transport_ready_us)
        transport_ready_us = timing->appconnect_us;
    metrics->transport_samples++;
    metrics->transport_total_us += timing->total_us;
    metrics->dns_us += timing->name_lookup_us;
    metrics->tcp_us += lite_elapsed_part(
        timing->connect_us, timing->name_lookup_us);
    metrics->tls_us += lite_elapsed_part(
        timing->appconnect_us, timing->connect_us);
    metrics->server_us += lite_elapsed_part(
        timing->first_byte_us, transport_ready_us);
    metrics->body_transfer_us += lite_elapsed_part(
        timing->total_us, timing->first_byte_us);
    metrics->admission_collect_us += lite_elapsed_part(
        request_wall_us, timing->total_us);
}

static bool lite_load_enqueue_supplemental(YoutubeLiteLoadJob *job)
{
    bool comments = job->route == YOUTUBE_LITE_ROUTE_WATCH;
    YoutubeLiteSupplementalRequest *prepared = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*prepared));
    if (prepared == NULL) return false;
    if (!lite_prepare_supplemental_request(
            job->session, job->url,
            job->identity_available ? &job->identity : NULL,
            youtube_lite_language_code(job->language), comments, job->comments_scan.token,
            job->chooser_target.login ? &job->chooser_target : NULL, prepared)) {
        budget_free(job->budget, prepared);
        return false;
    }
    job->supplemental = budget_calloc_category(
        job->budget, BUDGET_CATEGORY_RESOURCE,
        1, sizeof(*job->supplemental));
    if (job->supplemental == NULL) {
        budget_free(job->budget, prepared);
        return false;
    }
    job->supplemental->budget = job->budget;
    long remaining_ms = lite_load_remaining_timeout_ms(job);
    if (remaining_ms <= 0) {
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
        budget_free(job->budget, prepared);
        return false;
    }
    uint64_t request_started_us = tilefinch_platform_monotonic_time_us();
    job->request_id = fetch_scheduler_enqueue(
        job->scheduler, prepared->endpoint, &prepared->request,
        LITE_SUPPLEMENTAL_LIMIT(job->route), remaining_ms);
    if (job->request_id == 0) {
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
        budget_free(job->budget, prepared);
        return false;
    }
    job->request_started_us = request_started_us;
    snprintf(job->supplemental_url, sizeof(job->supplemental_url), "%s",
             prepared->endpoint);
    budget_free(job->budget, prepared);
    job->metrics.requests_started++;
    return true;
}

/*
 * A next page that could not be fetched. Building page one in its place
 * would put page one under the next page's link, whose own "Load more"
 * leads back to the same page: the reader goes round in a loop. The page
 * says so instead and offers the same link again. It is never cached.
 */
static YoutubeLiteLoadStatus lite_load_continuation_failed(
    YoutubeLiteLoadJob *job)
{
    YoutubeLiteHtml html = {.budget = job->budget,
        .channel_switching = job->session->provider_channel_switching};
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    youtube_lite_search_query(job->url, query);
    bool ok = youtube_lite_html_header(&html, query, "YouTube", false,
            job->compact_results, youtube_lite_session_signed_in(job->session),
            LITE_PAGE_PLAIN, NULL)
        && youtube_lite_html_ui_markup(&html,
            "<p class=empty>{{More results could not load.}}</p>"
            "<p><a id=yt-continuation-retry autofocus class=comments-link href=\"")
        && youtube_lite_html_escape(&html, job->url)
        && youtube_lite_html_ui_markup(&html,
            "\">{{Try again}}</a></p></main></body></html>");
    if (!ok || html.failed) {
        budget_free(job->budget, html.data);
        lite_load_job_fail(job, "YouTube next page could not load");
        return job->status;
    }
    youtube_lite_document_destroy(&job->document);
    job->document = (YoutubeLiteDocument) {
        .budget = job->budget,
        .html = html.data,
        .html_length = html.length,
        .route = job->route,
        .status_code = job->supplemental != NULL
            ? job->supplemental->status_code : job->primary_status_code
    };
    job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
    return job->status;
}

static bool lite_load_fallback_to_primary(YoutubeLiteLoadJob *job)
{
    if (job == NULL || !job->direct_continuation
        || job->fallback_attempted) return false;
    if (job->watch_facts_reused)
        browser_session_site_adapter_document_cache_remove(job->session,
            YOUTUBE_LITE_WATCH_CACHE_ADAPTER, job->fetch_url);
    if (job->supplemental != NULL) {
        fetch_result_destroy(job->supplemental);
        budget_free(job->budget, job->supplemental);
        job->supplemental = NULL;
    }
    youtube_lite_build_work_destroy(job->build);
    job->build = NULL;
    youtube_lite_document_destroy(&job->document);
    browser_session_site_adapter_state_remove(
        job->session, YOUTUBE_LITE_IDENTITY_CACHE_KEY);
    job->fallback_attempted = true;
    job->direct_continuation = false;
    job->watch_facts_reused = false;
    job->supplemental_fetched = false;
    job->identity_available = false;
    job->identity = (YoutubeLiteIdentity) {0};
    job->fact_scan_offset = 0;
    job->fact_scan_limit = 0;
    job->comments_scan = (YoutubeLiteCommentsScan) {0};
    if (!lite_load_enqueue_primary(job)) {
        lite_load_job_fail(
            job, "YouTube continuation fallback request could not start");
    }
    return true;
}

static YoutubeLiteLoadStatus lite_load_pump_step(
    YoutubeLiteLoadJob *job, const FetchPumpQuota *quota, size_t *work_bytes)
{
    if (job == NULL) return YOUTUBE_LITE_LOAD_FAILED;
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return job->status;
    bool identity_scan =
        job->phase == YOUTUBE_LITE_JOB_IDENTITY_API_KEY;
    bool comments_scan =
        job->phase == YOUTUBE_LITE_JOB_COMMENTS_PANEL
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_MARKER
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_COMMAND
        || job->phase == YOUTUBE_LITE_JOB_COMMENTS_TOKEN;
    if (identity_scan || comments_scan) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        job->metrics.build_slices++;
        bool advanced = identity_scan
            ? lite_load_identity_pump(job)
            : lite_load_comments_scan_pump(job);
        if (comments_scan) job->phase = job->comments_scan.phase;
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (!advanced) {
            lite_load_job_fail(job, "YouTube response fact scan failed");
        }
        return job->status;
    }
    if (job->phase == YOUTUBE_LITE_JOB_BUILD) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        job->metrics.build_slices++;
        /* Discover the small comments token alongside already-required build
           steps, not by retaining the response or adding a second load later.
           One bounded scan per pump; optional prefetch never delays emission. */
        if (!job->watch_facts_reused && job->route == YOUTUBE_LITE_ROUTE_WATCH
            && !job->supplemental_requested && job->decoded != NULL
            && !youtube_lite_description_view_requested(job->url)
            && job->comments_scan.phase != YOUTUBE_LITE_JOB_PREPARE)
            (void) lite_load_comments_scan_pump(job);
        if (job->build == NULL) {
            job->build = youtube_lite_build_work_create(
                job->budget, job->url,
                job->source.data, job->source.length,
                job->primary_source_bytes,
                job->supplemental_fetched
                    ? job->supplemental->data : NULL,
                job->supplemental_fetched
                    ? job->supplemental->length : 0,
                job->decoded, job->decoded_length,
                job->compact_results, false,
                job->error, sizeof(job->error));
            if (job->build != NULL) {
                job->build->language = job->language;
                job->build->signed_in = youtube_lite_session_signed_in(job->session);
                job->build->html.channel_switching = job->session->provider_channel_switching;
                if (job->hide_channel_banners) job->build->channel_banners = false;
            }
        } else {
            youtube_lite_build_work_pump(job->build);
        }
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (job->build != NULL
            && job->build->phase != YOUTUBE_LITE_BUILD_DONE
            && job->build->phase != YOUTUBE_LITE_BUILD_FAILED) {
            return YOUTUBE_LITE_LOAD_PENDING;
        }
        bool built = job->build != NULL
            && youtube_lite_build_work_take_document(
                job->build, &job->document);
        if (built) {
            const FetchResult *metadata =
                job->direct_continuation && job->supplemental_fetched
                    ? job->supplemental : NULL;
            job->document.status_code = metadata != NULL
                ? metadata->status_code : job->primary_status_code;
            snprintf(
                job->document.server, sizeof(job->document.server), "%s",
                metadata != NULL ? metadata->server : job->primary_server);
            snprintf(
                job->document.cf_mitigated,
                sizeof(job->document.cf_mitigated), "%s",
                metadata != NULL
                    ? metadata->cf_mitigated : job->primary_cf_mitigated);
            lite_document_cache_store(job);
            lite_watch_facts_store(job);
            job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        } else if (job->direct_continuation
                   && lite_load_fallback_to_primary(job)) {
            return job->status;
        } else {
            if (job->error[0] == '\0')
                snprintf(
                    job->error, sizeof(job->error),
                    "YouTube cooperative build failed");
            job->status = YOUTUBE_LITE_LOAD_FAILED;
        }
        youtube_lite_build_work_destroy(job->build);
        job->build = NULL;
        if (job->supplemental != NULL) {
            fetch_result_destroy(job->supplemental);
            budget_free(job->budget, job->supplemental);
            job->supplemental = NULL;
        }
        fetch_result_destroy(&job->source);
        /* The engine parses and lays out the document before it destroys
           this job; nothing reads the decoded data again. */
        if (job->decoded != NULL) budget_free(job->budget, job->decoded);
        job->decoded = NULL;
        job->decoded_length = 0;
        return job->status;
    }
    if (job->phase == YOUTUBE_LITE_JOB_DECODE) {
        size_t counters[LITE_SLICE_COUNTERS];
        lite_slice_counters(job, counters);
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        bool advanced = lite_load_decode_pump(job);
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        *work_bytes = lite_slice_record_work(job, counters);
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        job->metrics.build_us += elapsed_us;
        if (elapsed_us > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed_us;
        if (!advanced) {
            lite_load_job_fail(
                job, "YouTube initial data decode failed");
            return job->status;
        }
        return YOUTUBE_LITE_LOAD_PENDING;
    }
    if (job->phase == YOUTUBE_LITE_JOB_PREPARE) {
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        bool supplemental_enqueued = job->supplemental_requested
            && lite_load_enqueue_supplemental(job);
        uint64_t finished_us = tilefinch_platform_monotonic_time_us();
        uint64_t elapsed_us = finished_us >= started_us
            ? finished_us - started_us : 0;
        if (elapsed_us > job->metrics.maximum_irreducible_unit_us)
            job->metrics.maximum_irreducible_unit_us = elapsed_us;
        if (supplemental_enqueued) {
            job->phase = YOUTUBE_LITE_JOB_SUPPLEMENTAL;
        } else {
            if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
                return lite_channels_document(job, NULL, "{{The page could not be read}} (C1)");
            if (job->watch_facts_reused && job->comments_scan.token[0] != '\0'
                && lite_load_fallback_to_primary(job)) return job->status;
            if (job->continuation_page)
                return lite_load_continuation_failed(job);
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            if (job->supplemental_requested) {
                fprintf(
                    stderr, "youtube-lite supplemental data unavailable: "
                    "continuation/configuration missing or request rejected\n");
            }
#endif
            job->phase =
                (job->route != YOUTUBE_LITE_ROUTE_HOME
                 || youtube_lite_topics_requested(job->url))
                && job->decoded == NULL
                && job->source.data != NULL
                && !job->decode_attempted
                    ? YOUTUBE_LITE_JOB_DECODE
                    : YOUTUBE_LITE_JOB_BUILD;
            if (job->phase == YOUTUBE_LITE_JOB_BUILD)
                lite_load_release_unused_primary(job);
        }
        return YOUTUBE_LITE_LOAD_PENDING;
    }

    FetchPumpMetrics pump = {0};
    (void) fetch_scheduler_pump_bounded(
        job->scheduler, 1, 1, quota, &pump);
    lite_metrics_add_pump(&job->metrics, &pump);
    bool fetched = false;
    FetchResult *result = job->phase == YOUTUBE_LITE_JOB_PRIMARY
        ? &job->source : job->supplemental;
    if (result == NULL) {
        lite_load_job_fail(job, "YouTube load result storage is missing");
        return job->status;
    }
    if (!fetch_scheduler_take(
            job->scheduler, job->request_id, &fetched, result)) {
        return YOUTUBE_LITE_LOAD_PENDING;
    }
    job->request_id = 0;
    job->metrics.requests_completed++;
    uint64_t request_finished_us = tilefinch_platform_monotonic_time_us();
    uint64_t request_wall_us = request_finished_us >= job->request_started_us
        ? request_finished_us - job->request_started_us : 0;
    lite_metrics_add_transport(&job->metrics, result, request_wall_us);
    job->request_started_us = 0;
    if (job->signin_handoff) {
        /* The stream deliberately stops at accepted headers. No retry of a
           single-use URL, no source caching, and no website JS execution. */
        bool okay = job->signin_headers_accepted
            && youtube_lite_build_document_with_comments_decoded(job->budget,
                "https://www.youtube.com/?tilefinch_signin=1", NULL, 0, NULL, 0, &job->document,
                job->error, sizeof(job->error), NULL, 0,
                youtube_lite_session_signed_in(job->session), job->session->provider_channel_switching);
        youtube_lite_secure_release(result);
        if (okay) job->status = YOUTUBE_LITE_LOAD_SUCCEEDED;
        else lite_load_job_fail(job, "YouTube sign-in handoff not completed");
        return job->status;
    }
    if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS
        && (job->phase == YOUTUBE_LITE_JOB_SUPPLEMENTAL || !fetched)) {
        YoutubeLiteLoadStatus status = fetched ? lite_channels_response(job, result)
            : lite_channels_document(job, NULL, "{{Could not reach the site}} (C2)");
        youtube_lite_secure_release(result);
        return status;
    }
    if (!fetched) {
        if (job->phase == YOUTUBE_LITE_JOB_SUPPLEMENTAL) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            fprintf(stderr, "youtube-lite supplemental data unavailable: %s\n",
                    result->error[0] == '\0'
                        ? "transport failure" : result->error);
#endif
            if (lite_load_fallback_to_primary(job))
                return job->status;
            fetch_result_destroy(result);
            budget_free(job->budget, job->supplemental);
            job->supplemental = NULL;
            if (job->continuation_page)
                return lite_load_continuation_failed(job);
            job->phase = YOUTUBE_LITE_JOB_BUILD;
            lite_load_release_unused_primary(job);
            return YOUTUBE_LITE_LOAD_PENDING;
        }
        lite_load_job_fail(
            job, "YouTube page fetch failed: %s",
            result->error[0] == '\0'
                ? "transport failure" : result->error);
        fetch_result_destroy(result);
        return job->status;
    }

    if (job->phase == YOUTUBE_LITE_JOB_PRIMARY) {
        TilefinchRequestContext context =
            youtube_lite_primary_context(job->url, job->fetch_url);
        youtube_lite_accept_cookies(
            job->session, &context, &job->source, job->fetch_url);
        job->primary_source_bytes = job->source.length;
        job->primary_status_code = job->source.status_code;
        snprintf(
            job->primary_server, sizeof(job->primary_server), "%s",
            job->source.server);
        snprintf(
            job->primary_cf_mitigated,
            sizeof(job->primary_cf_mitigated), "%s",
            job->source.cf_mitigated);
        job->identity = (YoutubeLiteIdentity) {
            .version = YOUTUBE_LITE_IDENTITY_CACHE_VERSION
        };
        job->fact_scan_offset = 0;
        job->fact_scan_limit = job->source.length;
        job->phase = YOUTUBE_LITE_JOB_IDENTITY_API_KEY;
        return YOUTUBE_LITE_LOAD_PENDING;
    }

    if ((job->direct_continuation || job->channel_library)
        && (job->supplemental->status_code < 200
            || job->supplemental->status_code >= 300)) {
        if (lite_load_fallback_to_primary(job))
            return job->status;
        if (job->continuation_page)
            return lite_load_continuation_failed(job);
        lite_load_job_fail(
            job, "YouTube continuation request was rejected");
        return job->status;
    }
    job->supplemental_fetched = true;
    TilefinchRequestContext context =
        youtube_lite_supplemental_context(job->url, job->supplemental_url);
    youtube_lite_accept_cookies(
        job->session, &context, job->supplemental,
        job->supplemental_url);
    if (job->identity_available)
        (void) youtube_lite_identity_cache_put(job->session, &job->identity);
    if (job->watch_facts_reused) {
        job->build->supplemental = job->supplemental->data;
        job->build->supplemental_length = job->supplemental->length;
        youtube_lite_build_after_watch(job->build);
    }
    job->phase = YOUTUBE_LITE_JOB_BUILD;
    lite_load_release_unused_primary(job);
    return YOUTUBE_LITE_LOAD_PENDING;
}

YoutubeLiteLoadStatus youtube_lite_load_pump(
    YoutubeLiteLoadJob *job, const FetchPumpQuota *quota)
{
    if (job == NULL) return YOUTUBE_LITE_LOAD_FAILED;
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return job->status;
    job->metrics.pump_calls++;
    /* Keep the existing largest transform-unit envelope: a 48 KiB renderer
       window, a 16 KiB comments scan, and one bounded HTML emission. Coalesce
       small ready steps, including bounded fact/decode scans; never pump a
       second transport turn merely because the host happens to be fast. */
    const size_t maximum_work = 80u * 1024u;
    uint64_t maximum_time = quota != NULL && quota->maximum_time_us != 0
        ? quota->maximum_time_us : UINT64_C(10000);
    uint64_t started = tilefinch_platform_monotonic_time_us();
    size_t work = 0;
    bool transformed = false;
    for (unsigned step = 0; step < 8u; step++) {
        size_t network_before = job->metrics.network_pumps;
        size_t unit_work = 0;
        (void) lite_load_pump_step(job, quota, &unit_work);
        work += unit_work;
        if (job->metrics.network_pumps != network_before) break;
        transformed = true;
        if (job->status != YOUTUBE_LITE_LOAD_PENDING) break;
        uint64_t now = tilefinch_platform_monotonic_time_us();
        if (now < started || now - started >= maximum_time) break;
        size_t next_bound;
        if (job->phase == YOUTUBE_LITE_JOB_PREPARE) {
            next_bound = 0;
        } else if (job->phase == YOUTUBE_LITE_JOB_IDENTITY_API_KEY
                   || (job->phase >= YOUTUBE_LITE_JOB_COMMENTS_PANEL
                       && job->phase <= YOUTUBE_LITE_JOB_COMMENTS_TOKEN)) {
            next_bound = 16u * 1024u;
        } else if (job->phase == YOUTUBE_LITE_JOB_DECODE) {
            /* A marker-search step can also start decoding 16 KiB. An
               escape crossing its boundary consumes up to twelve more
               source bytes; reserve that before admitting another step. */
            next_bound = 32u * 1024u + 16u;
        } else if (job->phase == YOUTUBE_LITE_JOB_BUILD && job->build != NULL
                   && job->build->phase >= YOUTUBE_LITE_BUILD_EMIT_HEADER
                   && job->build->phase < YOUTUBE_LITE_BUILD_DONE) {
            /* Full descriptions can expand 8 KiB into escaped HTML. Other
               emission units contain only bounded card/control metadata.
               Reserve the concurrent optional comments scan as well. */
            next_bound = job->build->phase == YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION
                && job->build->description_requested ? 64u * 1024u : 32u * 1024u;
            if (!job->watch_facts_reused && job->route == YOUTUBE_LITE_ROUTE_WATCH
                && !job->supplemental_requested && job->decoded != NULL
                && !youtube_lite_description_view_requested(job->url)
                && job->comments_scan.phase != YOUTUBE_LITE_JOB_PREPARE)
                next_bound += 16u * 1024u;
        } else {
            break;
        }
        if (work > maximum_work || next_bound > maximum_work - work) break;
        if (!tilefinch_platform_cooperate("youtube-ready-phase", work)) {
            youtube_lite_load_cancel(job, "YouTube lightweight load interrupted");
            break;
        }
        /* Native feedback itself may consume the remaining time allowance. */
        now = tilefinch_platform_monotonic_time_us();
        if (now < started || now - started >= maximum_time) break;
    }
    job->metrics.transform_bytes += work;
    if (transformed) {
        uint64_t finished = tilefinch_platform_monotonic_time_us();
        uint64_t elapsed = finished >= started ? finished - started : 0;
        if (elapsed > job->metrics.maximum_transform_slice_us)
            job->metrics.maximum_transform_slice_us = elapsed;
        if (work > job->metrics.maximum_transform_slice_bytes)
            job->metrics.maximum_transform_slice_bytes = work;
        if (elapsed > maximum_time) job->metrics.transform_quota_overruns++;
    }
    return job->status;
}

YoutubeLiteLoadStatus youtube_lite_load_status(
    const YoutubeLiteLoadJob *job)
{
    return job == NULL ? YOUTUBE_LITE_LOAD_FAILED : job->status;
}

void youtube_lite_load_cancel(YoutubeLiteLoadJob *job,
                              const char *reason)
{
    if (job == NULL || job->status != YOUTUBE_LITE_LOAD_PENDING) return;
    const char *message = reason == NULL
        ? "YouTube lightweight load cancelled" : reason;
    if (job->request_id != 0) {
        (void) fetch_scheduler_cancel(
            job->scheduler, job->request_id, message);
    }
    snprintf(job->error, sizeof(job->error), "%s", message);
    job->status = YOUTUBE_LITE_LOAD_CANCELLED;
}

bool youtube_lite_load_take_document(
    YoutubeLiteLoadJob *job, YoutubeLiteDocument *document)
{
    if (job == NULL || document == NULL
        || job->status != YOUTUBE_LITE_LOAD_SUCCEEDED
        || job->document_taken) return false;
    *document = job->document;
    job->document = (YoutubeLiteDocument) {0};
    job->document_taken = true;
    return true;
}

bool youtube_lite_load_metrics(
    const YoutubeLiteLoadJob *job, YoutubeLiteLoadMetrics *metrics)
{
    if (job == NULL || metrics == NULL) return false;
    *metrics = job->metrics;
    if (job->status == YOUTUBE_LITE_LOAD_SUCCEEDED) {
        metrics->completion_per_mille = 1000;
        return true;
    }
    if (job->status != YOUTUBE_LITE_LOAD_PENDING) return true;
    switch (job->phase) {
    case YOUTUBE_LITE_JOB_PRIMARY: {
        size_t received = job->metrics.body_bytes;
        const size_t horizon = 256u * 1024u;
        size_t denominator = received > SIZE_MAX - horizon
            ? SIZE_MAX : received + horizon;
        size_t advance = received > SIZE_MAX / 400u
            ? 400u : received * 400u / denominator;
        metrics->completion_per_mille = 30u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_IDENTITY_API_KEY: {
        size_t advance = job->source.length == 0
            ? 0 : job->fact_scan_offset * 30u / job->source.length;
        metrics->completion_per_mille = 420u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_DECODE: {
        size_t offset = job->decoder.input > job->decode_search_offset
            ? job->decoder.input : job->decode_search_offset;
        if (offset > job->source.length) offset = job->source.length;
        size_t advance = job->source.length == 0
            ? 0 : offset * 150u / job->source.length;
        metrics->completion_per_mille = 450u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_COMMENTS_PANEL:
    case YOUTUBE_LITE_JOB_COMMENTS_MARKER:
    case YOUTUBE_LITE_JOB_COMMENTS_COMMAND:
    case YOUTUBE_LITE_JOB_COMMENTS_TOKEN:
        metrics->completion_per_mille = 610;
        break;
    case YOUTUBE_LITE_JOB_PREPARE:
        metrics->completion_per_mille = 620;
        break;
    case YOUTUBE_LITE_JOB_SUPPLEMENTAL: {
        size_t supplemental =
            job->metrics.body_bytes > job->primary_source_bytes
            ? job->metrics.body_bytes - job->primary_source_bytes : 0;
        const size_t horizon = 64u * 1024u;
        size_t denominator = supplemental > SIZE_MAX - horizon
            ? SIZE_MAX : supplemental + horizon;
        size_t advance = supplemental > SIZE_MAX / 150u
            ? 150u : supplemental * 150u / denominator;
        metrics->completion_per_mille = 650u + advance;
        break;
    }
    case YOUTUBE_LITE_JOB_BUILD: {
        size_t phase = job->build == NULL
            ? 0u : (size_t) job->build->phase;
        if (phase > (size_t) YOUTUBE_LITE_BUILD_DONE)
            phase = (size_t) YOUTUBE_LITE_BUILD_DONE;
        metrics->completion_per_mille =
            820u + phase * 170u / (size_t) YOUTUBE_LITE_BUILD_DONE;
        break;
    }
    default:
        break;
    }
    return true;
}

const char *youtube_lite_load_error(const YoutubeLiteLoadJob *job)
{
    return job == NULL ? "YouTube lightweight load is null" : job->error;
}

void youtube_lite_load_destroy(YoutubeLiteLoadJob *job)
{
    if (job == NULL) return;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_PROVIDER") != NULL) {
        fprintf(stderr, "youtube-provider: route=%d status=%d request-us=%llu "
                "build-us=%llu slices=%zu max-transform-us=%llu bytes=%zu\n",
                (int) job->route, (int) job->status,
                (unsigned long long) job->metrics.request_wall_us,
                (unsigned long long) job->metrics.build_us,
                job->metrics.build_slices,
                (unsigned long long) job->metrics.maximum_transform_slice_us,
                job->metrics.body_bytes);
    }
#endif
    Budget *budget = job->budget;
    if (job->status == YOUTUBE_LITE_LOAD_PENDING)
        youtube_lite_load_cancel(job, "YouTube lightweight load destroyed");
    fetch_scheduler_destroy(job->scheduler);
    if (job->supplemental != NULL) {
        if (job->route == YOUTUBE_LITE_ROUTE_ACCOUNT_CHANNELS)
            youtube_lite_secure_release(job->supplemental);
        else fetch_result_destroy(job->supplemental);
        budget_free(job->budget, job->supplemental);
    }
    fetch_result_destroy(&job->source);
    if (job->decoded != NULL) budget_free(job->budget, job->decoded);
    youtube_lite_build_work_destroy(job->build);
    youtube_lite_document_destroy(&job->document);
    if (job->signin_handoff) {
        youtube_lite_secure_wipe(job->url, sizeof(job->url));
        youtube_lite_secure_wipe(job->fetch_url, sizeof(job->fetch_url));
    }
    budget_free(budget, job);
}

bool youtube_lite_load(
    Budget *budget, BrowserSession *session, const char *url,
    size_t maximum_source_bytes, long timeout_ms,
    YoutubeLiteDocument *document, char *error, size_t error_size)
{
    if (document == NULL) {
        youtube_error(error, error_size, "invalid YouTube lite load");
        return false;
    }
    *document = (YoutubeLiteDocument) {0};
    YoutubeLiteLoadJob *job = youtube_lite_load_begin(
        budget, session, url, maximum_source_bytes, timeout_ms,
        error, error_size);
    if (job == NULL) return false;
    YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
    while (status == YOUTUBE_LITE_LOAD_PENDING)
        status = youtube_lite_load_pump(job, NULL);
    bool loaded = status == YOUTUBE_LITE_LOAD_SUCCEEDED
        && youtube_lite_load_take_document(job, document);
    if (!loaded) {
        youtube_error(error, error_size, "%s",
                   youtube_lite_load_error(job));
    }
    youtube_lite_load_destroy(job);
    return loaded;
}

bool youtube_lite_home_set_search_value(YoutubeLiteDocument *document,
                                      const char *value, size_t length)
{
    if (document == NULL || document->budget == NULL || document->html == NULL
        || document->route != YOUTUBE_LITE_ROUTE_HOME || value == NULL
        || length >= YOUTUBE_LITE_QUERY_LIMIT
        || memchr(value, '\0', length) != NULL) return false;
    const char *input = strstr(document->html, "<input id=yt-search ");
    const char *start = input == NULL ? NULL : strstr(input, " value=\"");
    if (start == NULL) return false;
    start += sizeof(" value=\"") - 1u;
    const char *end = strchr(start, '"');
    if (end == NULL) return false;
    YoutubeLiteHtml html = {.budget = document->budget};
    bool okay = youtube_lite_html_bytes(&html, document->html,
                               (size_t) (start - document->html))
        && youtube_lite_html_escape_bytes(&html, value, length)
        && youtube_lite_html_bytes(&html, end,
                           document->html_length - (size_t) (end - document->html));
    if (!okay) {
        budget_free(document->budget, html.data);
        return false;
    }
    budget_free(document->budget, document->html);
    document->html = html.data;
    document->html_length = html.length;
    return true;
}

void youtube_lite_document_destroy(YoutubeLiteDocument *document)
{
    if (document == NULL) return;
    if (document->budget != NULL && document->html != NULL)
        budget_free(document->budget, document->html);
    if (document->budget != NULL) budget_free(document->budget, document->playlist);
    *document = (YoutubeLiteDocument) {0};
}
