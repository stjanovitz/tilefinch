/* The cookie jar: RFC 6265bis parsing and storage, the Cookie header, the
   request-private overlay a redirect chain stages Set-Cookie into, seeds,
   and per-domain clearing. BrowserSession keeps the jar's storage; session.c
   reaches it through session_cookies.h. */
#include "session_cookies.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "tilefinch/budget.h"
#include "tilefinch/public_suffix.h"
#include "tilefinch/url.h"
#include "diagnostic_trace.h"
#include "fnv1a.h"

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_SESSION, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_SESSION, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_SESSION, (p), (s))

#define session_hash_bytes fnv1a64

static int month_number(const char *value)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    for (int month = 0; month < 12; month++) {
        if (strncasecmp(value, months + month * 3, 3) == 0) return month + 1;
    }
    return 0;
}

static int64_t days_from_civil(int year, unsigned month, unsigned day)
{
    year -= month <= 2;
    int era = (year >= 0 ? year : year - 399) / 400;
    unsigned yoe = (unsigned) (year - era * 400);
    unsigned adjusted_month = month > 2 ? month - 3 : month + 9;
    unsigned doy = (153u * adjusted_month + 2) / 5
                   + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t) era * 146097 + (int64_t) doe - 719468;
}

static bool cookie_date_delimiter(unsigned char c)
{
    return c == 0x09 || (c >= 0x20 && c <= 0x2f) || (c >= 0x3b && c <= 0x40)
           || (c >= 0x5b && c <= 0x60) || (c >= 0x7b && c <= 0x7e);
}

/* Reads one to `maximum` leading digits; the next byte must not be a digit. */
static bool cookie_date_number(const char **cursor, const char *end,
                               unsigned maximum, unsigned *value)
{
    const char *at = *cursor;
    unsigned digits = 0, number = 0;
    while (at < end && *at >= '0' && *at <= '9') {
        if (++digits > maximum) return false;
        number = number * 10u + (unsigned) (*at++ - '0');
    }
    if (digits == 0) return false;
    *cursor = at;
    *value = number;
    return true;
}

static bool cookie_date_time(const char *at, const char *end, unsigned *hour,
                             unsigned *minute, unsigned *second)
{
    return cookie_date_number(&at, end, 2, hour)
        && at < end && *at++ == ':'
        && cookie_date_number(&at, end, 2, minute)
        && at < end && *at++ == ':'
        && cookie_date_number(&at, end, 2, second);
}

/* The RFC 6265 section 5.1.1 cookie-date algorithm: servers use several forms
   (accounts.google.com sends "Tue, 07-Nov-2028 20:40:33 GMT"), and misreading
   one turns an expiry that deletes a cookie into a session cookie. */
static bool parse_cookie_date(const char *value, size_t length,
                              int64_t *epoch)
{
    if (length == 0 || length >= 96u) return false;
    bool have_time = false, have_day = false, have_month = false,
         have_year = false;
    unsigned hour = 0, minute = 0, second = 0, day = 0, month = 0, year = 0;
    const char *at = value, *end = value + length;
    while (at < end) {
        while (at < end && cookie_date_delimiter((unsigned char) *at)) at++;
        const char *token = at;
        while (at < end && !cookie_date_delimiter((unsigned char) *at)) at++;
        if (token == at) break;
        const char *number = token;
        if (!have_time
            && cookie_date_time(token, at, &hour, &minute, &second)) {
            have_time = true;
        } else if (!have_day
                   && cookie_date_number(&number, at, 2, &day)) {
            have_day = true;
        } else if (!have_month && at - token >= 3
                   && (month = (unsigned) month_number(token)) != 0) {
            have_month = true;
        } else if (!have_year
                   && cookie_date_number(&number, at, 4, &year)
                   && number - token >= 2) {
            have_year = true;
        }
    }
    if (!have_time || !have_day || !have_month || !have_year) return false;
    if (year <= 69) year += 2000;
    else if (year <= 99) year += 1900;
    static const unsigned char month_days[12] = {
        31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (day < 1 || day > month_days[month - 1] || year < 1601
        || hour > 23 || minute > 59 || second > 59) return false;
    *epoch = days_from_civil((int) year, month, day) * 86400
             + (int64_t) hour * 3600 + minute * 60 + second;
    return true;
}

/* Deterministic replay serves responses captured at an earlier wall-clock
   time. Cookie storage and serialization decisions must replay against that
   capture timeline, not the machine clock, or a short-lived cookie stored at
   capture time silently expires once the real clock passes its deadline and
   every later request in the trace stops matching. The replay layer advances
   this clock from served records' Date headers; zero means real time. */
static int64_t cookie_clock_override;

void browser_session_advance_cookie_clock(int64_t epoch_seconds)
{
    if (epoch_seconds > cookie_clock_override) {
        cookie_clock_override = epoch_seconds;
    }
}

int64_t session_cookie_now(void)
{
    return cookie_clock_override != 0 ? cookie_clock_override
                                      : (int64_t) time(NULL);
}

bool browser_cookie_parse_date(const char *value, size_t length,
                               int64_t *epoch_seconds)
{
    return parse_cookie_date(value, length, epoch_seconds);
}

const char *browser_cookie_entry_path(const BrowserCookieEntry *entry)
{
    if (entry == NULL) return "";
    return entry->path;
}

/* A request-private copy of the jar for one redirect chain: the live
   cookies (their strings in one block) and the allowed sites. The table
   grows only when a staged Set-Cookie needs a free slot. */
struct BrowserCookieOverlay {
    Budget *budget;
    bool site_data_allowed;
    BrowserCookieEntry *cookies;
    size_t cookie_capacity;
    char *pool;
    size_t cookie_bytes;
    size_t cookie_long_path_bytes;
    size_t maximum_cookie_bytes;
    size_t maximum_cookie_long_path_bytes;
    size_t cookie_clock;
    char (*third_party_cookie_allowed_sites)[BROWSER_ORIGIN_LIMIT];
    size_t third_party_cookie_allowed_site_count;
    const char *credential_cookie_site;
    const char *const *credential_cookie_names;
    size_t credential_cookie_name_count;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    /* The source session's diagnostics: the transport sends the Cookie
       header this overlay builds, so header omissions are counted here. */
    BrowserCookieDiagnostics *header_diagnostics;
#endif
};

typedef struct {
    Budget *budget;
    BudgetCategory category;
    /* The owner's table and its slot count, which grow through these. */
    BrowserCookieEntry **table;
    size_t *table_capacity;
    BrowserCookieEntry *cookies;
    size_t cookie_capacity;
    size_t *cookie_bytes;
    size_t *cookie_long_path_bytes;
    size_t maximum_cookie_bytes;
    size_t maximum_cookie_long_path_bytes;
    size_t *cookie_clock;
    const char (*third_party_cookie_allowed_sites)[BROWSER_ORIGIN_LIMIT];
    size_t third_party_cookie_allowed_site_count;
    const char *credential_cookie_site;
    const char *const *credential_cookie_names;
    size_t credential_cookie_name_count;
    BrowserCookieDiagnostics *diagnostics;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    /* Where cookie_string counts header omissions: set only for the
       request-private overlay, whose header is the one sent. */
    BrowserCookieDiagnostics *header_diagnostics;
#endif
} BrowserCookieStore;

static BrowserCookieStore browser_session_cookie_store(
    BrowserSession *session)
{
    return (BrowserCookieStore) {
        .budget = session == NULL ? NULL : session->budget,
        .category = BUDGET_CATEGORY_SESSION,
        .table = session == NULL ? NULL : &session->cookies,
        .table_capacity = session == NULL ? NULL : &session->cookie_capacity,
        .cookies = session == NULL ? NULL : session->cookies,
        .cookie_capacity = session == NULL ? 0 : session->cookie_capacity,
        .cookie_bytes = session == NULL ? NULL : &session->cookie_bytes,
        .cookie_long_path_bytes = session == NULL
            ? NULL : &session->cookie_long_path_bytes,
        .maximum_cookie_bytes = session == NULL
            ? 0 : session->maximum_cookie_bytes,
        .maximum_cookie_long_path_bytes = session == NULL
            ? 0 : session->maximum_cookie_long_path_bytes,
        .cookie_clock = session == NULL ? NULL : &session->cookie_clock
        , .third_party_cookie_allowed_sites = session == NULL ? NULL
            : (const char (*)[BROWSER_ORIGIN_LIMIT])
                session->third_party_cookie_allowed_sites
        , .third_party_cookie_allowed_site_count = session == NULL ? 0
            : session->third_party_cookie_allowed_site_count
        , .credential_cookie_site = session == NULL
            ? NULL : session->credential_cookie_site
        , .credential_cookie_names = session == NULL
            ? NULL : session->credential_cookie_names
        , .credential_cookie_name_count = session == NULL
            ? 0 : session->credential_cookie_name_count
        , .diagnostics = session == NULL ? NULL : &session->cookie_diagnostics
    };
}

static BrowserCookieStore browser_overlay_cookie_store(
    BrowserCookieOverlay *overlay)
{
    return (BrowserCookieStore) {
        .budget = overlay == NULL ? NULL : overlay->budget,
        .category = BUDGET_CATEGORY_RESOURCE,
        .table = overlay == NULL ? NULL : &overlay->cookies,
        .table_capacity = overlay == NULL ? NULL : &overlay->cookie_capacity,
        .cookies = overlay == NULL ? NULL : overlay->cookies,
        .cookie_capacity = overlay == NULL ? 0 : overlay->cookie_capacity,
        .cookie_bytes = overlay == NULL ? NULL : &overlay->cookie_bytes,
        .cookie_long_path_bytes = overlay == NULL
            ? NULL : &overlay->cookie_long_path_bytes,
        .maximum_cookie_bytes = overlay == NULL
            ? 0 : overlay->maximum_cookie_bytes,
        .maximum_cookie_long_path_bytes = overlay == NULL
            ? 0 : overlay->maximum_cookie_long_path_bytes,
        .cookie_clock = overlay == NULL ? NULL : &overlay->cookie_clock
        , .third_party_cookie_allowed_sites = overlay == NULL ? NULL
            : (const char (*)[BROWSER_ORIGIN_LIMIT])
                overlay->third_party_cookie_allowed_sites
        , .third_party_cookie_allowed_site_count = overlay == NULL ? 0
            : overlay->third_party_cookie_allowed_site_count
        , .credential_cookie_site = overlay == NULL
            ? NULL : overlay->credential_cookie_site
        , .credential_cookie_names = overlay == NULL
            ? NULL : overlay->credential_cookie_names
        , .credential_cookie_name_count = overlay == NULL
            ? 0 : overlay->credential_cookie_name_count
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        , .header_diagnostics = overlay == NULL
            ? NULL : overlay->header_diagnostics
#endif
    };
}

static bool cookie_store_third_party_allowed(
    const BrowserCookieStore *store, const TilefinchRequestContext *request)
{
    if (store == NULL || request == NULL) return false;
    /* A cross-site top-level navigation is changing the first-party site,
       not embedding that site as a third party. Its ordinary Lax/Strict
       rules still apply independently below. */
    if (request->top_level_navigation) return true;
    const char *top_level = request->top_level_url != NULL
        ? request->top_level_url : request->initiator_url;
    return session_security_site_list_contains(
        store->third_party_cookie_allowed_sites,
        store->third_party_cookie_allowed_site_count, top_level);
}

static BrowserCookieEntry *find_cookie(BrowserCookieStore *store,
                                       const char *domain, const char *path,
                                       size_t path_length,
                                       const char *name,
                                       const char *partition_key)
{
    for (size_t i = 0; i < store->cookie_capacity; i++) {
        BrowserCookieEntry *entry = &store->cookies[i];
        if (entry->value != NULL && strcmp(entry->domain, domain) == 0
            && entry->path_length == path_length
            && memcmp(
                   browser_cookie_entry_path(entry), path,
                   path_length) == 0
            && strcmp(entry->name, name) == 0
            && strcmp(entry->partition_key,
                      partition_key == NULL ? "" : partition_key) == 0) {
            return entry;
        }
    }
    return NULL;
}

/* A path this long counts against its own allowance, so a site cannot
   fill memory with paths the value quota does not see. */
static size_t cookie_long_path_length(size_t path_length)
{
    return path_length >= BROWSER_ORIGIN_LIMIT ? path_length : 0;
}

static void clear_cookie_entry(BrowserCookieStore *store,
                               BrowserCookieEntry *entry)
{
    if (store == NULL || entry == NULL || entry->value == NULL) return;
    *store->cookie_bytes -= entry->value_length;
    *store->cookie_long_path_bytes -= cookie_long_path_length(
        entry->path_length);
    if (!entry->pooled) budget_free(store->budget, entry->value);
    memset(entry, 0, sizeof(*entry));
}

static size_t cookie_strings_size(const BrowserCookieEntry *entry)
{
    return entry->value_length + entry->path_length + strlen(entry->domain)
        + strlen(entry->name) + strlen(entry->partition_key) + 5u;
}

static char *cookie_string_add(char **at, const char *text, size_t length)
{
    char *start = *at;
    memcpy(start, text, length);
    start[length] = '\0';
    *at = start + length + 1u;
    return start;
}

/* Copies the entry's strings to `at` (cookie_strings_size bytes) and points
   it at the copies; returns the end. */
static char *cookie_strings_move(BrowserCookieEntry *entry, char *at)
{
    entry->value = cookie_string_add(&at, entry->value, entry->value_length);
    entry->domain = cookie_string_add(
        &at, entry->domain, strlen(entry->domain));
    entry->path = cookie_string_add(&at, entry->path, entry->path_length);
    entry->name = cookie_string_add(&at, entry->name, strlen(entry->name));
    entry->partition_key = cookie_string_add(
        &at, entry->partition_key, strlen(entry->partition_key));
    return at;
}

/* Gives the entry its own block. `entry` may name borrowed strings. */
static bool cookie_entry_own(Budget *budget, BudgetCategory category,
                             BrowserCookieEntry *entry)
{
    char *block = budget_malloc_category(
        budget, category, cookie_strings_size(entry));
    if (block == NULL) return false;
    (void) cookie_strings_move(entry, block);
    entry->pooled = false;
    return true;
}

static void reclaim_expired_cookies(BrowserCookieStore *store, int64_t now)
{
    for (size_t i = 0; i < store->cookie_capacity; i++) {
        BrowserCookieEntry *entry = &store->cookies[i];
        if (entry->value != NULL && entry->expires_at != 0
            && entry->expires_at <= now) {
            clear_cookie_entry(store, entry);
        }
    }
}

typedef struct {
    char host[BROWSER_ORIGIN_LIMIT];
    const char *path;
    size_t path_length;
    bool secure;
} CookieURL;

static bool parse_cookie_url(const char *url, CookieURL *parsed)
{
    TilefinchUrl view;
    if (url == NULL || parsed == NULL
        || !tilefinch_url_parse_long(url, &view))
        return false;
    parsed->secure = tilefinch_url_is_secure(&view);
    size_t host_length = view.host_length;
    if (host_length == 0) return false;
    unsigned char ipv4[4];
    if (!view.ipv6_literal
        && tilefinch_host_ipv4(url + view.host_offset, host_length, ipv4)
               == TILEFINCH_HOST_IPV4_ADDRESS) {
        int written = snprintf(parsed->host, sizeof(parsed->host),
                               "%u.%u.%u.%u", (unsigned) ipv4[0],
                               (unsigned) ipv4[1], (unsigned) ipv4[2],
                               (unsigned) ipv4[3]);
        if (written <= 0 || (size_t) written >= sizeof(parsed->host))
            return false;
    } else {
        if (host_length >= sizeof(parsed->host)) return false;
        for (size_t i = 0; i < host_length; i++) {
            parsed->host[i] = (char) tolower(
                (unsigned char) url[view.host_offset + i]);
        }
        parsed->host[host_length] = '\0';
    }
    parsed->path = view.path_length == 0 ? "/" : url + view.path_offset;
    parsed->path_length = view.path_length == 0 ? 1 : view.path_length;
    return true;
}

static bool domain_matches(const char *host, const char *domain)
{
    return tilefinch_host_within(host, strlen(host), domain, strlen(domain));
}

static bool path_matches(const char *request_path, size_t request_length,
                         const char *cookie_path, size_t cookie_length)
{
    if (request_path == NULL || cookie_path == NULL || cookie_length == 0
        || request_length < cookie_length
        || memcmp(request_path, cookie_path, cookie_length) != 0) return false;
    return request_length == cookie_length
        || cookie_path[cookie_length - 1] == '/'
        || request_path[cookie_length] == '/';
}

static bool insecure_cookie_overlays_secure(
    const BrowserCookieStore *store, const char *name, const char *domain,
    const char *path, size_t path_length)
{
    if (store == NULL || name == NULL || domain == NULL || path == NULL)
        return false;
    for (size_t i = 0; i < store->cookie_capacity; i++) {
        const BrowserCookieEntry *existing = &store->cookies[i];
        if (existing->value == NULL || !existing->secure
            || strcmp(existing->name, name) != 0) {
            continue;
        }
        bool domains_overlap = domain_matches(domain, existing->domain)
            || domain_matches(existing->domain, domain);
        /* RFC 6265bis deliberately makes this comparison asymmetric: a new
           deeper path can shadow an existing Secure cookie, while a new
           broader or disjoint path cannot. */
        if (domains_overlap
            && path_matches(
                path, path_length, browser_cookie_entry_path(existing),
                existing->path_length)) return true;
    }
    return false;
}

/* The jar indexes of the cookies one request may send. Most requests need a
   few; the rest take a block from the store's budget. */
typedef struct {
    uint16_t *items;
    size_t count;
    size_t capacity;
    uint16_t inline_items[48];
} CookieCandidates;

_Static_assert(BROWSER_COOKIE_ENTRIES <= UINT16_MAX,
               "cookie indexes are stored in 16 bits");

static void cookie_candidates_release(const BrowserCookieStore *store,
                                      CookieCandidates *list)
{
    if (list->items != list->inline_items)
        budget_free(store->budget, list->items);
    list->items = list->inline_items;
    list->count = 0;
}

static bool cookie_candidates_room(const BrowserCookieStore *store,
                                   CookieCandidates *list)
{
    if (list->count < list->capacity) return true;
    /* Every remaining match fits: there are no more slots than this. */
    uint16_t *items = budget_alloc_array_category(
        store->budget, store->category,
        store->cookie_capacity, sizeof(*items));
    if (items == NULL) return false;
    memcpy(items, list->items, list->count * sizeof(*items));
    list->items = items;
    list->capacity = store->cookie_capacity;
    return true;
}

/* The cookies a request may send, in RFC 6265 Cookie-header order. The
   caller releases the list whatever this returns. */
static bool cookie_candidates(const BrowserCookieStore *store, const char *url,
                              const TilefinchRequestContext *request,
                              const TilefinchRequestFacts *facts,
                              bool include_http_only, CookieURL *parsed,
                              CookieCandidates *list)
{
    list->items = list->inline_items;
    list->count = 0;
    list->capacity = sizeof(list->inline_items)
        / sizeof(list->inline_items[0]);
    if (store == NULL || store->table == NULL) return false;
    if (!parse_cookie_url(url, parsed)) return false;
    int64_t now = session_cookie_now();
    char partition_key[BROWSER_ORIGIN_LIMIT] = {0};
    bool partition_key_ready = false;
    const char *top_level = request == NULL ? url
        : (request->top_level_url != NULL ? request->top_level_url
                                         : request->initiator_url);
    TilefinchRequestFacts analyzed;
    if (request != NULL && facts == NULL) {
        if (!tilefinch_request_context_analyze(request, &analyzed))
            analyzed = (TilefinchRequestFacts) {0};
        facts = &analyzed;
    }
    bool same_site = request == NULL || facts->same_site;
    /* SameSite needs the requesting document to be same-site with the top
       level as well (RFC 6265bis site for cookies); third-party admission
       compares only the top level with the target. */
    bool cookie_same_site = request == NULL || facts->cookie_same_site;
    bool third_party_allowed = same_site
        || cookie_store_third_party_allowed(store, request);
    bool lax_allowed = request == NULL || facts->allows_lax_cookie;
    for (size_t i = 0; i < store->cookie_capacity; i++) {
        const BrowserCookieEntry *entry = &store->cookies[i];
        if (entry->value == NULL
            || (entry->expires_at != 0 && entry->expires_at <= now)
            || (!include_http_only && entry->http_only)
            || (entry->secure && !parsed->secure)
            || (entry->host_only
                ? strcmp(parsed->host, entry->domain) != 0
                : !domain_matches(parsed->host, entry->domain))
            || !path_matches(
                   parsed->path, parsed->path_length,
                   browser_cookie_entry_path(entry), entry->path_length)
            || (entry->same_site == BROWSER_COOKIE_SAME_SITE_STRICT
                && !cookie_same_site)
            || ((entry->same_site == BROWSER_COOKIE_SAME_SITE_LAX
                 || entry->same_site == BROWSER_COOKIE_SAME_SITE_DEFAULT)
                && !lax_allowed)) {
            continue;
        }
        if (entry->partitioned) {
            if (!partition_key_ready) {
                if (top_level != NULL) {
                    (void) tilefinch_url_site_key(top_level, partition_key,
                                                  sizeof(partition_key));
                }
                partition_key_ready = true;
            }
            if (partition_key[0] == '\0'
                || strcmp(entry->partition_key, partition_key) != 0) {
                continue;
            }
        }
        if (!entry->partitioned && !third_party_allowed) continue;
        /* RFC 6265 serialization prefers more specific paths, then older
           creation times. This is observable for same-named cookies. */
        if (!cookie_candidates_room(store, list)) return false;
        uint16_t *candidates = list->items;
        size_t entry_path_length = entry->path_length;
        size_t position = list->count;
        while (position != 0) {
            const BrowserCookieEntry *previous =
                &store->cookies[candidates[position - 1]];
            size_t previous_path_length = previous->path_length;
            if (previous_path_length > entry_path_length
                || (previous_path_length == entry_path_length
                    && previous->creation_sequence
                           <= entry->creation_sequence)) {
                break;
            }
            candidates[position] = candidates[position - 1];
            position--;
        }
        candidates[position] = (uint16_t) i;
        list->count++;
    }
    return true;
}

/* Which cookies survive when a header would exceed its bound: 0 for the
   site's registered credential cookies, 1 for cookies the server marked
   HttpOnly or __Host-/__Secure- (session cookies are), 2 for the rest. */
static unsigned cookie_header_rank(const BrowserCookieStore *store,
                                   const CookieURL *parsed,
                                   const BrowserCookieEntry *entry)
{
    if (store->credential_cookie_names != NULL
        && store->credential_cookie_site != NULL
        && domain_matches(parsed->host, store->credential_cookie_site)) {
        for (size_t i = 0; i < store->credential_cookie_name_count; i++) {
            if (strcmp(entry->name, store->credential_cookie_names[i]) == 0)
                return 0;
        }
    }
    if (entry->http_only || strncasecmp(entry->name, "__Host-", 7) == 0
        || strncasecmp(entry->name, "__Secure-", 9) == 0) return 1;
    return 2;
}

static size_t cookie_pair_length(const BrowserCookieEntry *entry)
{
    return strlen(entry->name) + 1 + entry->value_length;
}

/* Where a header goes: a caller's buffer, a new string of its own size, or
   neither for a fingerprint alone. */
typedef struct {
    char *buffer;
    size_t capacity;
    Budget *owner;
    char **copy;
    size_t copy_limit;
    uint64_t *fingerprint;
} CookieOutput;

/* Marks the candidates that go out when they would exceed `limit`, and
   gives their total length. `drop` has one byte for each candidate. */
static size_t cookie_header_choose(const BrowserCookieStore *store,
                                   const CookieURL *parsed,
                                   const CookieCandidates *list,
                                   size_t limit, unsigned char *drop)
{
    /* Same-named cookies form one group, led by its first (most specific)
       member, which is the value a server reads. The group takes its
       leader's rank, and once a member is left out every later member is
       too, so a shadowed value is never sent in place of the one it
       shadows. */
    enum { COOKIE_KEEP = 0, COOKIE_DROP = 1 };
    memset(drop, COOKIE_DROP, list->count);
    size_t used = 0;
    for (unsigned rank = 0; rank < 3; rank++) {
        for (size_t at = 0; at < list->count; at++) {
            const BrowserCookieEntry *entry = &store->cookies[list->items[at]];
            const BrowserCookieEntry *leader = entry;
            bool shadowed_out = false;
            for (size_t before = 0; before < at; before++) {
                const BrowserCookieEntry *other =
                    &store->cookies[list->items[before]];
                if (strcmp(other->name, entry->name) != 0) continue;
                if (leader == entry) leader = other;
                if (drop[before] != COOKIE_KEEP) shadowed_out = true;
            }
            if (cookie_header_rank(store, parsed, leader) != rank
                || shadowed_out) continue;
            size_t needed = (used == 0 ? 0 : 2) + cookie_pair_length(entry);
            if (needed > limit - used) continue;
            used += needed;
            drop[at] = COOKIE_KEEP;
        }
    }
    return used;
}

static bool cookie_string(const BrowserCookieStore *store, const char *url,
                          const TilefinchRequestContext *request,
                          const TilefinchRequestFacts *facts,
                          bool include_http_only, const CookieOutput *output)
{
    bool writing = output->buffer != NULL && output->capacity != 0;
    if (writing) output->buffer[0] = '\0';
    if (output->copy != NULL) *output->copy = NULL;
    if (!writing && output->copy == NULL && output->fingerprint == NULL)
        return false;
    CookieURL parsed;
    CookieCandidates list;
    if (!cookie_candidates(store, url, request, facts, include_http_only,
                           &parsed, &list)) {
        cookie_candidates_release(store, &list);
        return false;
    }
    /* A fingerprint describes the header a page request sends. */
    bool bounded = !writing
        || output->capacity >= BROWSER_COOKIE_HEADER_CAPACITY;
    size_t limit = output->copy != NULL ? output->copy_limit
        : !writing || output->capacity > BROWSER_COOKIE_HEADER_LIMIT
        ? BROWSER_COOKIE_HEADER_LIMIT - 1 : output->capacity - 1;
    size_t total = 0;
    bool fits = true;
    for (size_t at = 0; at < list.count && fits; at++) {
        size_t needed = (at == 0 ? 0 : 2)
            + cookie_pair_length(&store->cookies[list.items[at]]);
        if (needed > limit - total) fits = false;
        else total += needed;
    }
    unsigned char *drop = NULL;
    /* Callers may deliberately treat cookie construction failure as an
       empty Cookie header. Never leave a sendable partial prefix. */
    if (!fits && bounded) {
        drop = budget_malloc_category(store->budget, store->category,
                                      list.count);
        if (drop != NULL)
            total = cookie_header_choose(store, &parsed, &list, limit, drop);
    }
    char *at_output = writing ? output->buffer : NULL;
    bool okay = fits || drop != NULL;
    if (okay && output->copy != NULL && total != 0) {
        at_output = budget_malloc_category(
            output->owner, store->category, total + 1);
        *output->copy = at_output;
        okay = at_output != NULL;
    }
    uint64_t hash = UINT64_C(1469598103934665603);
    size_t used = 0, dropped = 0;
    for (size_t at = 0; okay && at < list.count; at++) {
        if (drop != NULL && drop[at] != 0) {
            dropped++;
            continue;
        }
        const BrowserCookieEntry *entry = &store->cookies[list.items[at]];
        size_t name_length = strlen(entry->name);
        if (output->fingerprint != NULL) {
            if (used != 0) hash = session_hash_bytes(hash, "; ", 2);
            hash = session_hash_bytes(hash, entry->name, name_length);
            hash = session_hash_bytes(hash, "=", 1);
            hash = session_hash_bytes(hash, entry->value, entry->value_length);
        }
        if (at_output != NULL) {
            if (used != 0) {
                memcpy(at_output + used, "; ", 2);
                used += 2;
            }
            memcpy(at_output + used, entry->name, name_length);
            used += name_length;
            at_output[used++] = '=';
            memcpy(at_output + used, entry->value, entry->value_length);
            used += entry->value_length;
            at_output[used] = '\0';
        } else {
            used = 1;
        }
    }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    BrowserCookieDiagnostics *d = store->header_diagnostics;
    if ((writing || output->copy != NULL) && d != NULL && d->enabled
        && d->header_omissions <= SIZE_MAX - dropped)
        d->header_omissions += dropped;
#else
    (void) dropped;
#endif
    if (okay && output->fingerprint != NULL) *output->fingerprint = hash;
    budget_free(store->budget, drop);
    cookie_candidates_release(store, &list);
    return okay;
}

static bool cookie_string_buffer(const BrowserCookieStore *store,
                                 const char *url,
                                 const TilefinchRequestContext *request,
                                 const TilefinchRequestFacts *facts,
                                 bool include_http_only,
                                 char *output, size_t output_capacity)
{
    return cookie_string(
        store, url, request, facts, include_http_only,
        &(CookieOutput) { .buffer = output, .capacity = output_capacity });
}

bool browser_session_cookie_get(const BrowserSession *session,
                                const char *url, char *output,
                                size_t output_capacity)
{
    if (session != NULL && !session->site_data_allowed) {
        if (output == NULL || output_capacity == 0) return false;
        output[0] = '\0';
        return true;
    }
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string_buffer(
        &store, url, NULL, NULL, false, output, output_capacity);
}

bool browser_session_cookie_get_context(const BrowserSession *session,
                                        const TilefinchRequestContext *context,
                                        char *output, size_t output_capacity)
{
    if (context == NULL || context->target_url == NULL) {
        if (output != NULL && output_capacity != 0) output[0] = '\0';
        return false;
    }
    if (session != NULL && !session->site_data_allowed) {
        if (output == NULL || output_capacity == 0) return false;
        output[0] = '\0';
        return true;
    }
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string_buffer(&store, context->target_url, context, NULL,
                                false, output, output_capacity);
}

bool browser_session_cookie_get_copy(const BrowserSession *session,
                                     const TilefinchRequestContext *context,
                                     char **cookies)
{
    if (cookies == NULL) return false;
    *cookies = NULL;
    if (session == NULL || context == NULL || context->target_url == NULL)
        return false;
    if (!session->site_data_allowed) return true;
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string(
        &store, context->target_url, context, NULL, false,
        &(CookieOutput) { .owner = store.budget, .copy = cookies,
                          .copy_limit = SIZE_MAX / 2u });
}

bool browser_session_cookie_header(const BrowserSession *session,
                                   const char *url, char *output,
                                   size_t output_capacity)
{
    if (session != NULL && !session->site_data_allowed) {
        if (output == NULL || output_capacity == 0) return false;
        output[0] = '\0';
        return true;
    }
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string_buffer(&store, url, &context, NULL, true, output,
                                output_capacity);
}

bool browser_session_cookie_header_context(
    const BrowserSession *session, const TilefinchRequestContext *context,
    char *output, size_t output_capacity)
{
    TilefinchRequestFacts facts;
    if (!tilefinch_request_context_analyze(context, &facts)) {
        if (output != NULL && output_capacity != 0) output[0] = '\0';
        return false;
    }
    return browser_session_cookie_header_request_facts(
        session, context, &facts, output, output_capacity);
}

bool browser_session_cookie_header_request_facts(
    const BrowserSession *session, const TilefinchRequestContext *context,
    const TilefinchRequestFacts *facts,
    char *output, size_t output_capacity)
{
    if (session == NULL || context == NULL || facts == NULL
        || facts->source != context || !facts->valid
        || output == NULL || output_capacity == 0) {
        if (output != NULL && output_capacity != 0) output[0] = '\0';
        return false;
    }
    if (!session->site_data_allowed) {
        output[0] = '\0';
        return true;
    }
    if (!facts->sends_credentials) {
        output[0] = '\0';
        return true;
    }
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string_buffer(
        &store, context->target_url, context, facts, true,
        output, output_capacity);
}

bool browser_session_cookie_header_fingerprint_context(
    const BrowserSession *session, const TilefinchRequestContext *context,
    uint64_t *fingerprint)
{
    if (fingerprint != NULL) *fingerprint = 0;
    TilefinchRequestFacts facts;
    if (session == NULL || context == NULL || fingerprint == NULL
        || !tilefinch_request_context_analyze(context, &facts)) return false;
    if (!session->site_data_allowed || !facts.sends_credentials) {
        *fingerprint = UINT64_C(1469598103934665603);
        return true;
    }
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    return cookie_string(
        &store, context->target_url, context, &facts, true,
        &(CookieOutput) { .fingerprint = fingerprint });
}

bool browser_session_cookie_value_context(
    const BrowserSession *session, const TilefinchRequestContext *context,
    const char *name, const char **value, size_t *length)
{
    if (value != NULL) *value = NULL;
    if (length != NULL) *length = 0;
    TilefinchRequestFacts facts;
    if (session == NULL || context == NULL || name == NULL || value == NULL
        || length == NULL || !session->site_data_allowed
        || !tilefinch_request_context_analyze(context, &facts)
        || !facts.sends_credentials) return false;
    BrowserCookieStore store = browser_session_cookie_store(
        (BrowserSession *) session);
    CookieURL parsed;
    CookieCandidates list;
    bool found = false;
    /* An incomplete list is still in header order: what it holds is right. */
    (void) cookie_candidates(&store, context->target_url, context, &facts,
                             true, &parsed, &list);
    for (size_t candidate = 0; candidate < list.count && !found;
         candidate++) {
        const BrowserCookieEntry *entry =
            &session->cookies[list.items[candidate]];
        if (strcmp(entry->name, name) != 0) continue;
        *value = entry->value;
        *length = entry->value_length;
        found = true;
    }
    cookie_candidates_release(&store, &list);
    return found;
}

void browser_session_set_credential_cookies(
    BrowserSession *session, const char *site,
    const char *const *names, size_t name_count)
{
    if (session == NULL) return;
    bool valid = site != NULL && names != NULL && name_count != 0;
    session->credential_cookie_site = valid ? site : NULL;
    session->credential_cookie_names = valid ? names : NULL;
    session->credential_cookie_name_count = valid ? name_count : 0;
}

/* Creation order is observable when paths have equal specificity. If a long
   session (or a replay seed near SIZE_MAX) exhausts the monotonic counter,
   renumber the live cookies in place, in the same order: each round gives
   the lowest number not yet given back. */
static void cookie_clock_make_room(BrowserCookieStore *store)
{
    if (store == NULL || store->cookies == NULL || store->cookie_clock == NULL
        || *store->cookie_clock < SIZE_MAX - 1) return;
    size_t given = 0, floor = 0;
    for (;;) {
        BrowserCookieEntry *next = NULL;
        for (size_t i = 0; i < store->cookie_capacity; i++) {
            BrowserCookieEntry *entry = &store->cookies[i];
            if (entry->value == NULL || entry->creation_sequence <= floor
                || (next != NULL && entry->creation_sequence
                                        >= next->creation_sequence)) continue;
            next = entry;
        }
        if (next == NULL) break;
        floor = next->creation_sequence;
        next->creation_sequence = ++given;
    }
    *store->cookie_clock = given;
}

typedef enum {
    COOKIE_DIAGNOSTIC_BYTES,
    COOKIE_DIAGNOSTIC_SLOT,
    COOKIE_DIAGNOSTIC_ALLOCATION,
    COOKIE_DIAGNOSTIC_POLICY_IGNORED,
    COOKIE_DIAGNOSTIC_EVICTION
} CookieDiagnosticKind;

static void cookie_diagnostic_add(BrowserCookieStore *store,
                                  CookieDiagnosticKind kind)
{
    BrowserCookieDiagnostics *d = store == NULL ? NULL : store->diagnostics;
    if (d == NULL || !d->enabled) return;
    size_t *counter = &d->evictions;
    switch (kind) {
    case COOKIE_DIAGNOSTIC_BYTES: counter = &d->byte_refusals; break;
    case COOKIE_DIAGNOSTIC_SLOT: counter = &d->slot_refusals; break;
    case COOKIE_DIAGNOSTIC_ALLOCATION: counter = &d->allocation_refusals; break;
    case COOKIE_DIAGNOSTIC_POLICY_IGNORED: counter = &d->policy_ignored; break;
    case COOKIE_DIAGNOSTIC_EVICTION: break;
    }
    if (*counter != SIZE_MAX) (*counter)++;
}

/* Adds free slots to the owner's table (never past BROWSER_COOKIE_ENTRIES)
   and points `store` at the new table. */
static bool cookie_table_grow(BrowserCookieStore *store)
{
    size_t capacity = store->cookie_capacity;
    if (capacity >= BROWSER_COOKIE_ENTRIES) return false;
    size_t step = capacity / 2u < 8u ? 8u : capacity / 2u;
    if (step > BROWSER_COOKIE_ENTRIES - capacity)
        step = BROWSER_COOKIE_ENTRIES - capacity;
    BrowserCookieEntry *cookies = budget_calloc_category(
        store->budget, store->category, capacity + step, sizeof(*cookies));
    /* Under budget pressure, one more slot still stores the cookie. */
    if (cookies == NULL) {
        step = 1u;
        cookies = budget_calloc_category(
            store->budget, store->category, capacity + step,
            sizeof(*cookies));
    }
    if (cookies == NULL) return false;
    if (capacity != 0)
        memcpy(cookies, store->cookies, capacity * sizeof(*cookies));
    budget_free(store->budget, store->cookies);
    *store->table = store->cookies = cookies;
    *store->table_capacity = store->cookie_capacity = capacity + step;
    return true;
}

/* Eviction must not become a back door around the protections cookie_set_raw
   enforces on an exact-key overwrite.  Script (!from_http) may never retire
   an HttpOnly cookie, and an insecure origin may never retire a Secure one
   -- otherwise enough scripted writes evict the session cookie and the next
   write forges it. */
static bool cookie_evictable(const BrowserCookieEntry *entry, bool from_http,
                             bool secure)
{
    return entry->value != NULL && (from_http || !entry->http_only)
        && (secure || !entry->secure);
}

typedef struct {
    BrowserCookieEntry *entry;
    const char *site;
    size_t weight;
} CookieVictim;

static const char *cookie_eviction_site_suffix(const char *domain)
{
    if (domain == NULL || domain[0] == '\0') return "";
    char site[BROWSER_ORIGIN_LIMIT];
    if (!tilefinch_registrable_domain(domain, site, sizeof(site)))
        return domain;
    size_t domain_len = strlen(domain);
    size_t site_len = strlen(site);
    if (site_len <= domain_len
        && strcmp(domain + (domain_len - site_len), site) == 0) {
        return domain + (domain_len - site_len);
    }
    return domain;
}

static int cookie_age_order(const CookieVictim *a, const CookieVictim *b)
{
    return (a->entry->creation_sequence > b->entry->creation_sequence)
         - (a->entry->creation_sequence < b->entry->creation_sequence);
}

static int cookie_domain_order(const void *left, const void *right)
{
    const CookieVictim *a = left, *b = right;
    int site = strcmp(a->site, b->site);
    return site ? site : cookie_age_order(a, b);
}

static int cookie_weight_order(const void *left, const void *right)
{
    const CookieVictim *a = left, *b = right;
    if (a->weight != b->weight) return a->weight > b->weight ? -1 : 1;
    return cookie_age_order(a, b);
}

/* A registrable site's oldest eligible cookie goes first, preventing
   subdomain splitting from keeping each subdomain below another site's
   weight. The weight at which its next one becomes eligible is known up
   front: subtract the first one's weight, not the protected cookies'.
   Sorting by those decreasing weights gives the whole eviction sequence
   without rescanning the jar per victim. */
static CookieVictim *cookie_eviction_order(BrowserCookieStore *store,
    bool from_http, bool secure, bool bytes, BrowserCookieEntry *exclude,
    size_t *count)
{
    CookieVictim *order = budget_alloc_array_category(
        store->budget, store->category,
        store->cookie_capacity, sizeof(*order));
    if (!order) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_ALLOCATION);
        return NULL;
    }
    size_t n = 0;
    for (size_t i = 0; i < store->cookie_capacity; i++) {
        BrowserCookieEntry *entry = &store->cookies[i];
        if (entry != exclude && entry->value) {
            order[n].entry = entry;
            order[n].site = cookie_eviction_site_suffix(entry->domain);
            order[n].weight = 0u;
            n++;
        }
    }
    qsort(order, n, sizeof(*order), cookie_domain_order);
    size_t used = 0;
    for (size_t i = 0; i < n;) {
        size_t end = i, weight = 0;
        const char *site = order[i].site;
        while (end < n && !strcmp(site, order[end].site)) {
            weight += bytes ? order[end].entry->value_length + 1u : 1u;
            end++;
        }
        for (; i < end; i++) {
            BrowserCookieEntry *entry = order[i].entry;
            if (!cookie_evictable(entry, from_http, secure)
                || (bytes && !entry->value_length)) continue;
            order[used++] = (CookieVictim){entry, site, weight};
            weight -= bytes ? entry->value_length + 1u : 1u;
        }
    }
    qsort(order, used, sizeof(*order), cookie_weight_order);
    *count = used;
    return order;
}

static bool cookie_set_raw(BrowserCookieStore *store,
                       const TilefinchRequestContext *request,
                       const char *cookie, bool from_http)
{
    if (store == NULL || store->budget == NULL
        || store->table == NULL || store->cookie_bytes == NULL
        || store->cookie_long_path_bytes == NULL
        || store->cookie_clock == NULL
        || cookie == NULL || request == NULL
        || !tilefinch_request_context_valid(request)
        || !tilefinch_request_sends_credentials(request)) return false;
    for (const unsigned char *at = (const unsigned char *) cookie;
         *at != '\0'; at++) {
        if (*at < 0x20 || *at >= 0x7f) return false;
    }
    const char *url = request == NULL ? NULL : request->target_url;
    CookieURL parsed;
    if (!parse_cookie_url(url, &parsed)) return false;
    const char *equals = strchr(cookie, '=');
    if (equals == NULL) return false;
    size_t name_length = (size_t) (equals - cookie);
    while (name_length > 0 && isspace((unsigned char) cookie[name_length - 1])) {
        name_length--;
    }
    const char *value = equals + 1;
    while (isspace((unsigned char) *value)) value++;
    const char *end = strchr(value, ';');
    size_t value_length = end == NULL ? strlen(value) : (size_t) (end - value);
    while (value_length > 0
           && isspace((unsigned char) value[value_length - 1])) value_length--;
    if (name_length == 0 || name_length >= BROWSER_KEY_LIMIT) return false;
    static const char separators[] = "()<>@,;:\\\"/[]?={} \t";
    for (size_t i = 0; i < name_length; i++) {
        unsigned char byte = (unsigned char) cookie[i];
        if (byte <= 0x20 || byte >= 0x7f
            || strchr(separators, (int) byte) != NULL) return false;
    }
    char name[BROWSER_KEY_LIMIT];
    memcpy(name, cookie, name_length); name[name_length] = '\0';
    char domain[BROWSER_ORIGIN_LIMIT];
    snprintf(domain, sizeof(domain), "%s", parsed.host);
    const char *path = "/";
    size_t path_length = 1;
    for (size_t i = parsed.path_length; i > 1; i--) {
        if (parsed.path[i - 1] == '/') {
            path = parsed.path;
            path_length = i - 1;
            break;
        }
    }
    bool host_only = true, domain_attribute_present = false;
    bool path_attribute_present = false;
    bool secure = false, http_only = false;
    BrowserCookieSameSite same_site = BROWSER_COOKIE_SAME_SITE_DEFAULT;
    bool partitioned = false, remove = false;
    bool max_age_valid = false, expires_valid = false;
    int64_t max_age = 0, expires_at = 0;
    const char *attribute = end == NULL ? NULL : end + 1;
    while (attribute != NULL && *attribute != '\0') {
        while (*attribute == ';' || isspace((unsigned char) *attribute)) {
            attribute++;
        }
        const char *attribute_end = strchr(attribute, ';');
        size_t attribute_length = attribute_end == NULL
                                  ? strlen(attribute)
                                  : (size_t) (attribute_end - attribute);
        while (attribute_length > 0
               && isspace((unsigned char) attribute[attribute_length - 1])) {
            attribute_length--;
        }
        const char *attribute_equals = memchr(attribute, '=', attribute_length);
        size_t key_length = attribute_equals == NULL ? attribute_length
                            : (size_t) (attribute_equals - attribute);
        while (key_length > 0
               && isspace((unsigned char) attribute[key_length - 1])) {
            key_length--;
        }
        const char *attribute_value = attribute_equals == NULL ? ""
                                      : attribute_equals + 1;
        size_t attribute_value_length = attribute_equals == NULL ? 0
            : attribute_length - (size_t) (attribute_value - attribute);
        while (attribute_value_length > 0
               && isspace((unsigned char) *attribute_value)) {
            attribute_value++; attribute_value_length--;
        }
        if (key_length == 6 && strncasecmp(attribute, "Domain", 6) == 0
            && attribute_value_length != 0) {
            domain_attribute_present = true;
            if (*attribute_value == '.') {
                attribute_value++; attribute_value_length--;
            }
            if (attribute_value_length == 0
                || attribute_value_length >= sizeof(domain)) return false;
            for (size_t i = 0; i < attribute_value_length; i++) {
                domain[i] = (char) tolower((unsigned char) attribute_value[i]);
            }
            domain[attribute_value_length] = '\0';
            if (!domain_matches(parsed.host, domain)) return false;
            bool exact_host = strcmp(parsed.host, domain) == 0;
            bool public_suffix = false;
            if (!tilefinch_public_suffix_classify(domain, &public_suffix)) {
                /* Exact invalid/non-DNS hosts remain safely host-only. A
                   parent scope is never inferred without PSL classification. */
                if (!exact_host) return false;
                host_only = true;
            } else if (public_suffix) {
                /* RFC 6265's public-suffix exception admits an exact request
                   host but deliberately turns it back into a host-only cookie. */
                if (!exact_host) return false;
                host_only = true;
            } else {
                host_only = false;
            }
        } else if (key_length == 4
                   && strncasecmp(attribute, "Path", 4) == 0
                   && attribute_value_length != 0
                   && attribute_value[0] == '/') {
            path = attribute_value;
            path_length = attribute_value_length;
            path_attribute_present = true;
        } else if (key_length == 6
                   && strncasecmp(attribute, "Secure", 6) == 0) {
            secure = true;
        } else if (key_length == 8
                   && strncasecmp(attribute, "HttpOnly", 8) == 0) {
            http_only = from_http;
        } else if (key_length == 8
                   && strncasecmp(attribute, "SameSite", 8) == 0) {
            if (attribute_value_length == 4
                && strncasecmp(attribute_value, "None", 4) == 0) {
                same_site = BROWSER_COOKIE_SAME_SITE_NONE;
            } else if (attribute_value_length == 3
                       && strncasecmp(attribute_value, "Lax", 3) == 0) {
                same_site = BROWSER_COOKIE_SAME_SITE_LAX;
            } else if (attribute_value_length == 6
                       && strncasecmp(attribute_value, "Strict", 6) == 0) {
                same_site = BROWSER_COOKIE_SAME_SITE_STRICT;
            }
        } else if (key_length == 11
                   && strncasecmp(attribute, "Partitioned", 11) == 0) {
            partitioned = true;
        } else if (key_length == 7
                   && strncasecmp(attribute, "Max-Age", 7) == 0
                   && attribute_value_length != 0
                   && attribute_value_length < 32) {
            char number[32];
            memcpy(number, attribute_value, attribute_value_length);
            number[attribute_value_length] = '\0';
            char *after = NULL;
            long long parsed_age = strtoll(number, &after, 10);
            if (after != number && *after == '\0') {
                max_age_valid = true;
                max_age = (int64_t) parsed_age;
            }
        } else if (key_length == 7
                   && strncasecmp(attribute, "Expires", 7) == 0) {
            expires_valid = parse_cookie_date(attribute_value,
                                              attribute_value_length,
                                              &expires_at);
        }
        attribute = attribute_end == NULL ? NULL : attribute_end + 1;
    }
    int64_t now = session_cookie_now();
    if (max_age_valid) {
        if (max_age <= 0) remove = true;
        else expires_at = max_age > INT64_MAX - now
                          ? INT64_MAX : now + max_age;
    } else if (expires_valid && expires_at <= now) {
        remove = true;
    }
    if (tilefinch_trace_cookie()) {
        fprintf(stderr, "cookie-store host=%s domain=%s path=%.*s name=%s remove=%d expires-valid=%d expires-delta=%lld max-age-valid=%d\n",
                parsed.host, domain, (int) path_length, path,
                name, remove, expires_valid,
                (long long) (expires_valid ? expires_at - now : 0),
                max_age_valid);
    }
    if (secure && !parsed.secure) return false;
    if (same_site == BROWSER_COOKIE_SAME_SITE_NONE && !secure) return false;
    if (partitioned && !secure) return false;
    /* Partitioned cookies remain available cross-site. Ordinary cookies are
       ignored (rather than turning a valid response into a network error)
       unless the top-level site has an explicit bounded grant. */
    if (!partitioned && !tilefinch_request_same_site(request)
        && !cookie_store_third_party_allowed(store, request)) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_POLICY_IGNORED);
        return true;
    }
    if (path_length == 0 || path_length >= BROWSER_COOKIE_LONG_PATH_LIMIT) {
        return false;
    }
    if (strncasecmp(name, "__Secure-", 9) == 0 && (!secure || !parsed.secure))
        return false;
    if (strncasecmp(name, "__Host-", 7) == 0
        && (!secure || !parsed.secure || domain_attribute_present
            || !path_attribute_present
            || path_length != 1 || path[0] != '/')) return false;
    char partition_key[BROWSER_ORIGIN_LIMIT] = {0};
    if (partitioned) {
        const char *top_level = request->top_level_url != NULL
            ? request->top_level_url : request->initiator_url;
        if (top_level == NULL
            || !tilefinch_url_site_key(top_level, partition_key,
                                    sizeof(partition_key))) return false;
    }
    /* Expired cookies are absent from the logical jar, so they must not keep
       occupying its slots or byte quota. Reclaim only after the new
       cookie has passed syntax and security validation, but before matching
       or selecting an insertion slot. */
    reclaim_expired_cookies(store, now);
    /* An insecure origin must not create a same-named, more-specific cookie
       which serializes ahead of an applicable Secure cookie. This comparison
       spans compatible domain/path scopes and partitioned/unpartitioned jars,
       not only the exact storage key. */
    if (!secure && !parsed.secure
        && insecure_cookie_overlays_secure(
               store, name, domain, path, path_length)) {
        return false;
    }
    BrowserCookieEntry *entry = find_cookie(
        store, domain, path, path_length, name, partition_key);
    /* Preserve the separate exact-key non-HTTP protection for HttpOnly. */
    if (entry != NULL && !from_http && entry->http_only) return false;
    if (remove) {
        clear_cookie_entry(store, entry);
        return true;
    }
    bool can_retire_secure = secure || parsed.secure;
    bool grow = false;
    BrowserCookieEntry *evicted = NULL;
    if (entry == NULL) {
        BrowserCookieEntry *oldest_domain = NULL;
        size_t domain_count = 0;
        for (size_t i = 0; i < store->cookie_capacity; i++) {
            BrowserCookieEntry *candidate = &store->cookies[i];
            if (candidate->value == NULL) {
                if (entry == NULL) entry = candidate;
                continue;
            }
            if (strcmp(candidate->domain, domain) != 0) continue;
            domain_count++;
            if (cookie_evictable(candidate, from_http, can_retire_secure)
                && (oldest_domain == NULL
                    || candidate->creation_sequence
                           < oldest_domain->creation_sequence))
                oldest_domain = candidate;
        }
        if (domain_count >= BROWSER_COOKIE_PER_DOMAIN_LIMIT) {
            evicted = entry = oldest_domain;
        } else if (entry == NULL
                   && store->cookie_capacity < BROWSER_COOKIE_ENTRIES) {
            /* The table grows only once the cookie has passed its checks
               and its strings are allocated, so a refused cookie leaves
               the table as it was. */
            grow = true;
        } else if (entry == NULL) {
            size_t count;
            CookieVictim *order = cookie_eviction_order(store, from_http,
                can_retire_secure, false, NULL, &count);
            if (!order) return false;
            if (count) evicted = entry = order[0].entry;
            budget_free(store->budget, order);
        }
    }
    if (entry == NULL && !grow) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_SLOT);
        return false;
    }
    bool replacing = !grow && evicted == NULL && entry->value != NULL;
    size_t old_length = grow ? 0 : entry->value_length;
    size_t old_long_path_length =
        grow ? 0 : cookie_long_path_length(entry->path_length);
    /* Over the byte quota older cookies make room, under the same rule as a
       slot: the newest cookie is the one the site needs next. Refused only
       when eviction could not free enough. */
    size_t retained_bytes = *store->cookie_bytes - old_length;
    if (value_length > store->maximum_cookie_bytes) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_BYTES);
        return false;
    }
    size_t room = store->maximum_cookie_bytes - value_length;
    if (retained_bytes > room) {
        size_t evictable_bytes = 0;
        for (size_t i = 0; i < store->cookie_capacity; i++) {
            const BrowserCookieEntry *candidate = &store->cookies[i];
            if (candidate != entry
                && cookie_evictable(candidate, from_http, can_retire_secure))
                evictable_bytes += candidate->value_length;
        }
        if (retained_bytes - evictable_bytes > room) {
            cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_BYTES);
            return false;
        }
    }
    if (*store->cookie_long_path_bytes - old_long_path_length
            + cookie_long_path_length(path_length)
        > store->maximum_cookie_long_path_bytes) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_BYTES);
        return false;
    }
    BrowserCookieEntry created = {
        /* Copied, never written through. */
        .value = (char *) value, .value_length = value_length,
        .domain = domain, .path = path, .path_length = path_length,
        .name = name, .partition_key = partition_key,
        .expires_at = expires_at, .same_site = same_site,
        .host_only = host_only, .secure = secure, .http_only = http_only,
        .partitioned = partitioned
    };
    if (!cookie_entry_own(store->budget, store->category, &created)) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_ALLOCATION);
        return false;
    }
    CookieVictim *order = NULL;
    size_t count = 0;
    if (retained_bytes > room) {
        order = cookie_eviction_order(store, from_http, can_retire_secure,
                                      true, entry, &count);
        if (!order) {
            budget_free(store->budget, created.value);
            return false;
        }
        /* A byte eviction also supplies a slot. Growing would invalidate
           the plan's pointers, and allocate a table we don't need. */
        if (grow) entry = order[0].entry;
    } else if (grow) {
        size_t first_new = store->cookie_capacity;
        if (!cookie_table_grow(store)) {
            cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_ALLOCATION);
            budget_free(store->budget, created.value);
            return false;
        }
        entry = &store->cookies[first_new];
    }
    if (evicted != NULL)
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_EVICTION);
    if (replacing) created.creation_sequence = entry->creation_sequence;
    if (!grow) clear_cookie_entry(store, entry);
    for (size_t i = 0; i < count && *store->cookie_bytes > room; i++) {
        cookie_diagnostic_add(store, COOKIE_DIAGNOSTIC_EVICTION);
        clear_cookie_entry(store, order[i].entry);
    }
    budget_free(store->budget, order);
    if (!replacing) {
        cookie_clock_make_room(store);
        created.creation_sequence = ++*store->cookie_clock;
    }
    *entry = created;
    *store->cookie_bytes += value_length;
    *store->cookie_long_path_bytes += cookie_long_path_length(path_length);
    return true;
}

static bool cookie_set(BrowserCookieStore *store,
                       const TilefinchRequestContext *request,
                       const char *cookie, bool from_http)
{
    bool okay = cookie_set_raw(store, request, cookie, from_http);
    BrowserCookieDiagnostics *d = store == NULL ? NULL : store->diagnostics;
    if (d != NULL && d->enabled) {
        if (!okay && d->refused != SIZE_MAX) d->refused++;
#ifndef __PSP__
        size_t *attempts = from_http ? &d->http_attempts : &d->script_attempts;
        if (*attempts != SIZE_MAX) (*attempts)++;
        if (store->cookie_bytes != NULL
            && *store->cookie_bytes > d->peak_value_bytes)
            d->peak_value_bytes = *store->cookie_bytes;
#endif
    }
    return okay;
}

void browser_session_cookie_diagnostics(BrowserSession *session, bool enable,
                                        BrowserCookieDiagnostics *diagnostics)
{
    if (session == NULL) {
        if (diagnostics != NULL) *diagnostics = (BrowserCookieDiagnostics) {0};
        return;
    }
    if (enable) session->cookie_diagnostics.enabled = true;
    if (diagnostics != NULL) *diagnostics = session->cookie_diagnostics;
}

bool browser_session_cookie_set(BrowserSession *session, const char *url,
                                const char *cookie)
{
    if (session == NULL || !session->site_data_allowed) return false;
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    BrowserCookieStore store = browser_session_cookie_store(session);
    return cookie_set(&store, &context, cookie, false);
}

bool browser_session_cookie_set_http(BrowserSession *session,
                                     const char *url, const char *cookie)
{
    if (session == NULL || !session->site_data_allowed) return false;
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    BrowserCookieStore store = browser_session_cookie_store(session);
    return cookie_set(&store, &context, cookie, true);
}

bool browser_session_cookie_set_context(
    BrowserSession *session, const TilefinchRequestContext *context,
    const char *cookie)
{
    if (session == NULL || !session->site_data_allowed) return false;
    BrowserCookieStore store = browser_session_cookie_store(session);
    return context != NULL && cookie_set(&store, context, cookie, false);
}

bool browser_session_cookie_set_http_context(
    BrowserSession *session, const TilefinchRequestContext *context,
    const char *cookie)
{
    if (session == NULL || !session->site_data_allowed) return false;
    BrowserCookieStore store = browser_session_cookie_store(session);
    return context != NULL && cookie_set(&store, context, cookie, true);
}

static bool cookie_seed_text_valid(const char *value, size_t capacity,
                                   bool allow_empty)
{
    if (value == NULL || capacity == 0) return false;
    const char *end = memchr(value, '\0', capacity);
    if (end == NULL) return false;
    size_t length = (size_t) (end - value);
    if ((!allow_empty && length == 0) || length >= capacity) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) value[i];
        if (byte < 0x20 || byte >= 0x7f) return false;
    }
    return true;
}

static bool cookie_seed_entry_valid(const BrowserCookieSeedEntry *entry)
{
    if (entry == NULL
        || !cookie_seed_text_valid(entry->domain,
                                   sizeof(entry->domain), false)
        || !cookie_seed_text_valid(entry->path,
                                   sizeof(entry->path), false)
        || entry->path[0] != '/'
        || !cookie_seed_text_valid(entry->name,
                                   sizeof(entry->name), false)
        || !cookie_seed_text_valid(entry->partition_key,
                                   sizeof(entry->partition_key), true)
        || entry->same_site > BROWSER_COOKIE_SAME_SITE_NONE
        /* Keep SIZE_MAX outside the imported identity space. Ordinary
           insertion compacts a near-exhausted clock before incrementing. */
        || entry->creation_sequence == 0
        || entry->creation_sequence == SIZE_MAX
        || (entry->same_site == BROWSER_COOKIE_SAME_SITE_NONE
            && !entry->secure)
        || (entry->partitioned
            && (!entry->secure || entry->partition_key[0] == '\0'))
        || (!entry->partitioned && entry->partition_key[0] != '\0')
        || (strncasecmp(entry->name, "__Secure-", 9) == 0
            && !entry->secure)
        || (strncasecmp(entry->name, "__Host-", 7) == 0
            && (!entry->secure || !entry->host_only
                || strcmp(entry->path, "/") != 0))) return false;
    static const char separators[] = "()<>@,;:\\\"/[]?={} \t";
    for (const unsigned char *at = (const unsigned char *) entry->name;
         *at != '\0'; at++) {
        if (*at <= 0x20 || *at >= 0x7f
            || strchr(separators, (int) *at) != NULL) return false;
    }
    return true;
}

bool browser_session_cookie_import_redacted_seed(
    BrowserSession *session, const BrowserCookieSeedEntry *entries,
    size_t count)
{
    if (session == NULL || session->budget == NULL
        || !session->site_data_allowed
        || count > BROWSER_COOKIE_ENTRIES
        || (count != 0 && entries == NULL)
        || session->cookie_bytes != 0
        || session->cookie_long_path_bytes != 0
        || session->cookie_clock != 0) {
        return false;
    }
    for (size_t i = 0; i < session->cookie_capacity; i++) {
        if (session->cookies[i].value != NULL) return false;
    }
    size_t total = 0;
    size_t maximum_sequence = 0;
    for (size_t i = 0; i < count; i++) {
        const BrowserCookieSeedEntry *entry = &entries[i];
        if (!cookie_seed_entry_valid(entry)
            || entry->value_length > session->maximum_cookie_bytes - total) {
            return false;
        }
        total += entry->value_length;
        if (entry->creation_sequence > maximum_sequence) {
            maximum_sequence = entry->creation_sequence;
        }
        for (size_t prior = 0; prior < i; prior++) {
            const BrowserCookieSeedEntry *other = &entries[prior];
            if (entry->creation_sequence == other->creation_sequence
                || (strcmp(entry->domain, other->domain) == 0
                    && strcmp(entry->path, other->path) == 0
                    && strcmp(entry->name, other->name) == 0
                    && strcmp(entry->partition_key,
                              other->partition_key) == 0)) return false;
        }
    }
    BrowserCookieStore store = browser_session_cookie_store(session);
    bool okay = true;
    while (okay && store.cookie_capacity < count)
        okay = cookie_table_grow(&store);
    for (size_t i = 0; okay && i < count; i++) {
        const BrowserCookieSeedEntry *seed = &entries[i];
        BrowserCookieEntry *entry = &store.cookies[i];
        char *placeholder = budget_malloc(
            session->budget, seed->value_length + 1);
        if (placeholder != NULL) {
            memset(placeholder, 'x', seed->value_length);
            /* A trace seed describes the logical jar at its capture
               boundary. It is session-lifetime (no expiry), so wall-clock
               drift cannot expire it before deterministic replay consumes
               the captured responses. */
            *entry = (BrowserCookieEntry) {
                .value = placeholder, .value_length = seed->value_length,
                .domain = seed->domain, .path = seed->path,
                .path_length = strlen(seed->path), .name = seed->name,
                .partition_key = seed->partition_key,
                .creation_sequence = seed->creation_sequence,
                .same_site = seed->same_site, .host_only = seed->host_only,
                .secure = seed->secure, .http_only = seed->http_only,
                .partitioned = seed->partitioned
            };
        }
        okay = placeholder != NULL
            && cookie_entry_own(session->budget, store.category, entry);
        budget_free(session->budget, placeholder);
        if (!okay) memset(entry, 0, sizeof(*entry));
    }
    if (!okay) {
        /* No cookie is counted yet, so releasing them must not uncount. */
        session->cookie_bytes = total;
        session_cookies_release(session);
        session->cookie_bytes = 0;
        return false;
    }
    session->cookie_bytes = total;
    session->cookie_clock = maximum_sequence;
    return true;
}

void session_cookies_release(BrowserSession *session)
{
    BrowserCookieStore store = browser_session_cookie_store(session);
    for (size_t i = 0; i < session->cookie_capacity; i++)
        clear_cookie_entry(&store, &session->cookies[i]);
    budget_free(session->budget, session->cookies);
    session->cookies = NULL;
    session->cookie_capacity = 0;
}

void browser_session_cookie_clear(BrowserSession *session)
{
    if (session == NULL || session->budget == NULL) return;
    session_cookies_release(session);
    session->cookie_clock = 0;
    memset(&session->site_adapter_state, 0,
           sizeof(session->site_adapter_state));
    browser_session_site_adapter_document_cache_clear(session);
}

static bool site_cookie_matches(
    const BrowserCookieEntry *entry, const CookieURL *parsed)
{
    return entry != NULL && parsed != NULL && entry->value != NULL
        && (entry->host_only
            ? strcmp(parsed->host, entry->domain) == 0
            : domain_matches(parsed->host, entry->domain));
}

bool browser_session_cookie_clear_domain(BrowserSession *session,
                                         const char *url)
{
    CookieURL parsed;
    if (session == NULL || session->budget == NULL || url == NULL
        || !parse_cookie_url(url, &parsed)) return false;
    BrowserCookieStore store = browser_session_cookie_store(session);
    for (size_t i = 0; i < session->cookie_capacity; i++) {
        BrowserCookieEntry *entry = &session->cookies[i];
        if (entry->value != NULL && domain_matches(entry->domain, parsed.host))
            clear_cookie_entry(&store, entry);
    }
    memset(&session->site_adapter_state, 0, sizeof(session->site_adapter_state));
    browser_session_site_adapter_document_cache_clear(session);
    return true;
}

size_t browser_session_cookie_clear_named(
    BrowserSession *session, const char *url,
    bool (*accept)(const char *name))
{
    CookieURL parsed;
    if (session == NULL || session->budget == NULL || url == NULL
        || accept == NULL || !parse_cookie_url(url, &parsed)) return 0;
    BrowserCookieStore store = browser_session_cookie_store(session);
    size_t cleared = 0;
    for (size_t i = 0; i < session->cookie_capacity; i++) {
        BrowserCookieEntry *entry = &session->cookies[i];
        if (entry->value != NULL && domain_matches(entry->domain, parsed.host)
            && accept(entry->name)) {
            clear_cookie_entry(&store, entry);
            cleared++;
        }
    }
    return cleared;
}

BrowserCookieOverlay *browser_session_cookie_overlay_create(
    Budget *budget, const BrowserSession *source)
{
    if (budget == NULL || source == NULL || source->budget == NULL) return NULL;
    BrowserCookieOverlay *overlay = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*overlay));
    if (overlay == NULL) return NULL;
    overlay->budget = budget;
    overlay->site_data_allowed = source->site_data_allowed;
    overlay->maximum_cookie_bytes = source->maximum_cookie_bytes;
    overlay->maximum_cookie_long_path_bytes =
        source->maximum_cookie_long_path_bytes;
    overlay->cookie_clock = source->cookie_clock;
    overlay->credential_cookie_site = source->credential_cookie_site;
    overlay->credential_cookie_names = source->credential_cookie_names;
    overlay->credential_cookie_name_count =
        source->credential_cookie_name_count;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    overlay->header_diagnostics =
        (BrowserCookieDiagnostics *) &source->cookie_diagnostics;
#endif
    size_t sites = source->third_party_cookie_allowed_site_count;
    if (sites > BROWSER_SECURITY_SITE_LIMIT) sites = BROWSER_SECURITY_SITE_LIMIT;
    if (sites != 0) {
        overlay->third_party_cookie_allowed_sites = budget_alloc_array_category(
            budget, BUDGET_CATEGORY_RESOURCE,
            sites, sizeof(overlay->third_party_cookie_allowed_sites[0]));
        if (overlay->third_party_cookie_allowed_sites == NULL) {
            browser_cookie_overlay_destroy(overlay);
            return NULL;
        }
        memcpy(overlay->third_party_cookie_allowed_sites,
               source->third_party_cookie_allowed_sites,
               sites * sizeof(overlay->third_party_cookie_allowed_sites[0]));
        overlay->third_party_cookie_allowed_site_count = sites;
    }
    /* A blocked session still gets a valid request-private jar, but it is
       intentionally empty. This closes the transport path that otherwise
       bypasses the public cookie-header gate. */
    if (!source->site_data_allowed) return overlay;
    size_t live = 0, strings = 0;
    for (size_t i = 0; i < source->cookie_capacity; i++) {
        if (source->cookies[i].value == NULL) continue;
        live++;
        strings += cookie_strings_size(&source->cookies[i]);
    }
    if (live == 0) return overlay;
    overlay->cookies = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, live, sizeof(*overlay->cookies));
    overlay->pool = budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, strings);
    if (overlay->cookies == NULL || overlay->pool == NULL) {
        browser_cookie_overlay_destroy(overlay);
        return NULL;
    }
    char *pool = overlay->pool;
    for (size_t i = 0; i < source->cookie_capacity; i++) {
        if (source->cookies[i].value == NULL) continue;
        BrowserCookieEntry *copy = &overlay->cookies[overlay->cookie_capacity++];
        *copy = source->cookies[i];
        pool = cookie_strings_move(copy, pool);
        copy->pooled = true;
    }
    overlay->cookie_bytes = source->cookie_bytes;
    overlay->cookie_long_path_bytes = source->cookie_long_path_bytes;
    return overlay;
}

bool browser_cookie_overlay_header_context(
    const BrowserCookieOverlay *overlay,
    const TilefinchRequestContext *context,
    char *output, size_t output_capacity)
{
    if (overlay == NULL || context == NULL
        || !tilefinch_request_context_valid(context)
        || output == NULL || output_capacity == 0) {
        if (output != NULL && output_capacity != 0) output[0] = '\0';
        return false;
    }
    if (!overlay->site_data_allowed) {
        output[0] = '\0';
        return true;
    }
    if (!tilefinch_request_sends_credentials(context)) {
        output[0] = '\0';
        return true;
    }
    BrowserCookieStore store = browser_overlay_cookie_store(
        (BrowserCookieOverlay *) overlay);
    return cookie_string_buffer(&store, context->target_url, context, NULL,
                                true, output, output_capacity);
}

bool browser_cookie_overlay_header_copy(
    const BrowserCookieOverlay *overlay,
    const TilefinchRequestContext *context, Budget *budget, char **header)
{
    if (header == NULL) return false;
    *header = NULL;
    if (overlay == NULL || context == NULL || budget == NULL
        || !tilefinch_request_context_valid(context)) return false;
    if (!overlay->site_data_allowed
        || !tilefinch_request_sends_credentials(context)) return true;
    BrowserCookieStore store = browser_overlay_cookie_store(
        (BrowserCookieOverlay *) overlay);
    return cookie_string(
        &store, context->target_url, context, NULL, true,
        &(CookieOutput) { .owner = budget, .copy = header,
                          .copy_limit = BROWSER_COOKIE_HEADER_LIMIT - 1u });
}

bool browser_cookie_overlay_set_http_context(
    BrowserCookieOverlay *overlay,
    const TilefinchRequestContext *context,
    const char *cookie)
{
    if (overlay == NULL || !overlay->site_data_allowed) return false;
    BrowserCookieStore store = browser_overlay_cookie_store(overlay);
    return context != NULL && cookie_set(&store, context, cookie, true);
}

void browser_cookie_overlay_destroy(BrowserCookieOverlay *overlay)
{
    if (overlay == NULL) return;
    Budget *budget = overlay->budget;
    if (budget != NULL) {
        for (size_t i = 0; i < overlay->cookie_capacity; i++) {
            if (!overlay->cookies[i].pooled)
                budget_free(budget, overlay->cookies[i].value);
        }
        budget_free(budget, overlay->cookies);
        budget_free(budget, overlay->pool);
        budget_free(budget, overlay->third_party_cookie_allowed_sites);
        budget_free(budget, overlay);
    }
}

bool session_cookie_site_usage(const BrowserSession *session, const char *url,
                               BrowserSiteDataUsage *usage)
{
    CookieURL parsed;
    if (!parse_cookie_url(url, &parsed)) return false;
    int64_t now = session_cookie_now();
    for (size_t at = 0; at < session->cookie_capacity; at++) {
        const BrowserCookieEntry *entry = &session->cookies[at];
        if (!site_cookie_matches(entry, &parsed)
            || (entry->expires_at != 0 && entry->expires_at <= now))
            continue;
        usage->cookie_count++;
        usage->cookie_bytes += entry->value_length + strlen(entry->name)
            + entry->path_length;
    }
    return true;
}

bool session_cookie_clear_site(BrowserSession *session, const char *url)
{
    CookieURL parsed;
    if (!parse_cookie_url(url, &parsed)) return false;
    BrowserCookieStore store = browser_session_cookie_store(session);
    for (size_t at = 0; at < session->cookie_capacity; at++)
        if (site_cookie_matches(&session->cookies[at], &parsed))
            clear_cookie_entry(&store, &session->cookies[at]);
    return true;
}
