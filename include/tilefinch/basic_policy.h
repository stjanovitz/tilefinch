#ifndef TILEFINCH_BASIC_POLICY_H
#define TILEFINCH_BASIC_POLICY_H
#include "tilefinch/preferences.h"
#include "tilefinch/runtime_types.h"

/*
 * Shared Basic view fallback policy (docs/BASIC_VIEW.md), kept
 * free of firmware and engine state so every setting and trigger is a host
 * test. The engine decides whether a page qualifies
 * (browser_engine_prepare_basic_view_recovery: scripts stopped or failed,
 * author work settled, memory-limited or blank/without a usable action); these
 * functions decide what the browser does with that answer.
 */
typedef enum {
    /* Nothing to do: the raw page stays as it is. */
    BROWSER_BASIC_DECISION_KEEP_PAGE = 0,
    /* Live author work may still reveal the page; ask again later. */
    BROWSER_BASIC_DECISION_DEFER,
    /* Present the prepared Basic view now (Automatic). */
    BROWSER_BASIC_DECISION_SWITCH,
    /* Keep the raw page and offer the prepared Basic view (Ask). */
    BROWSER_BASIC_DECISION_ASK,
    /* The page qualified but Basic could not be prepared. */
    BROWSER_BASIC_DECISION_UNAVAILABLE
} BrowserBasicFallbackDecision;

/* Whether the automatic seam may consult the engine at all. Off never
   prepares a Basic tree by itself, and an explicit Reader request (manual or
   per-site) owns the page's one extracted-view slot. */
bool browser_basic_fallback_consulted(BrowserBasicFallbackMode mode,
                                  bool explicit_reader_request);

BrowserBasicFallbackDecision browser_basic_fallback_decide(
    BrowserBasicFallbackMode mode, BrowserBasicViewRecovery recovery);

/* After a page runtime turn: whether a committed page whose scripts have
   failed (the turn failed, memory admission failed, the realm retired, or a
   live realm was refused memory and the page shows little:
   browser_engine_page_memory_recovery_due) should be re-examined for the
   fallback. Pages are otherwise examined only at
   commit; this happens at most once per navigation (failure_examined). */
bool browser_basic_fallback_recheck(BrowserBasicFallbackMode mode,
                                bool extracted_view_active,
                                bool recovery_pending, bool runtime_ok,
                                bool memory_limited_or_retired,
                                bool failure_examined);

/* A failed navigation whose document arrived (2xx) may succeed as a
   script-free load; transport and HTTP failures cannot (a cancelled one
   offers no recovery at all). */
bool browser_basic_fallback_navigation_reloadable(long http_status,
                                              bool internal_url);

/* Whether the page the browser opened at boot gets the post-navigation
   examination every later navigation gets at commit (declared media card,
   blank-page recovery, automatic Reader): a loaded web page, not native
   Home or another internal page. The boot load commits outside the
   interactive loop, so without this it is asked only by a later recheck. */
bool browser_basic_fallback_boot_page_examined(bool loaded, bool native_home,
                                           bool internal_url);

/*
 * Basic view by default (docs/BASIC_VIEW.md, "Opening in Basic view by
 * default"). Under Automatic, a site whose page's scripts ran out of memory
 * on an earlier visit (its SMEM note, tilefinch_settings_site_script_memory_
 * stopped) opens in Basic view: the load runs with page JavaScript off and
 * its commit is presented in Basic view with a notice that offers the full
 * page. "Try full page" loads that address once with scripts; when that full
 * page commits the site's note is forgotten, and the next memory stop notes
 * it again. Ask and Off keep the "Load without scripts?" offer instead.
 *
 * Basic view is used only where it keeps what the page offers: when the
 * script-free page has form controls Basic view would leave out (a currency
 * converter's amount field, a POST form), almost no text (an app shell that
 * needs its scripts), or a redirect took it to another site, the page loads
 * again with its scripts and the requested site keeps the offer instead.
 * The site is remembered for the session, and in the profile (SMEMFULL,
 * tilefinch_settings_site_loads_in_full) while URL history is on. Only GET
 * navigations open in Basic view, and a per-site Reader choice wins.
 *
 * The notice takes X (Try full page) and O only the first time a site is
 * presented this session; later pages of the site get it as a plain status,
 * and Page tools keeps Try full page.
 *
 * One state per browser: a navigation start, its commit or failure, and the
 * reader's request move it. Kept free of firmware state.
 */

typedef enum {
    /* An ordinary commit. */
    BROWSER_BASIC_DEFAULT_COMMIT_NONE = 0,
    /* The commit opened in Basic view by default: present it
       (browser_basic_default_presentable, then _presented or
       _keep_full_page). */
    BROWSER_BASIC_DEFAULT_COMMIT_BASIC,
    /* The full page the reader asked for committed. */
    BROWSER_BASIC_DEFAULT_COMMIT_FULL
} BrowserBasicDefaultCommit;

/* Normalized request identity for a pending Basic reload, not DOM identity. */
bool browser_basic_same_request(const char *a, const char *b);

/* Why a page whose JavaScript the profile allows opens in Basic view, if it
   does: only under Automatic and only for a noted site. */
BrowserBasicDefaultReason browser_basic_default_reason(
    BrowserBasicFallbackMode mode, bool javascript_allowed,
    bool script_memory_noted);

/* A top-level navigation to URL with METHOD (NULL is GET) starts: returns
   the page JavaScript policy for this load (false when it opens in Basic
   view by default). A pending "Try full page" for the same address is used
   up here; any other navigation drops it. */
bool browser_basic_default_navigation(BrowserBasicDefault *state,
                                  const TilefinchSettings *profile,
                                  const char *url, const char *method);

/* The reader chose "Try full page" for URL; the caller then reloads it. */
void browser_basic_default_request_full_page(BrowserBasicDefault *state,
                                         const char *url);

/* A page committed at LOADED_URL. A committed full page forgets the note
   of its site (and of the requested address's site, after a redirect);
   *profile_changed says whether the profile changed (mark it dirty). */
BrowserBasicDefaultCommit browser_basic_default_commit(BrowserBasicDefault *state,
                                               TilefinchSettings *profile,
                                               const char *loaded_url,
                                               bool *profile_changed);

/* The load failed or was cancelled before a commit (see also
   browser_basic_default_abandon). */
void browser_basic_default_failed(BrowserBasicDefault *state);

/* A Basic commit is left to Reader instead: the reader's Reader request,
   or the site's "always Reader" choice. */
bool browser_basic_default_reader_wins(const TilefinchSettings *profile,
                                   const char *loaded_url,
                                   bool reader_requested);

/* Whether the prepared Basic view of the script-free commit at LOADED_URL
   may be presented by default: it keeps every visible form control, the
   page has text to read (SCRIPT_HEAVY_SHELL_TEXT_BYTES), and it is on the
   requested site or a noted one. */
bool browser_basic_default_presentable(const BrowserBasicDefault *state,
                                   const TilefinchSettings *profile,
                                   const char *loaded_url,
                                   const ReaderDocumentAnalysis *analysis);

/* The script-free commit is not presented in Basic view: the requested
   address's site loads with scripts for the rest of the session, and,
   with REMEMBER (the page itself was the reason), in the profile too; the
   caller reloads the page. True when the profile changed. */
bool browser_basic_default_keep_full_page(BrowserBasicDefault *state,
                                      TilefinchSettings *profile,
                                      const char *loaded_url, bool remember);

/* The commit at LOADED_URL is presented in Basic view by default. True
   when its notice may take X and O: the site's first this session. */
bool browser_basic_default_presented(BrowserBasicDefault *state,
                                     const char *loaded_url, uint64_t document_id);

/* A fragment or pushState keeps the offer; another DOM at the same URL
   cannot inherit it. */
bool browser_basic_default_page_current(const BrowserBasicDefault *state,
                                       uint64_t document_id);

/* Whether the "Load without scripts?" offer is shown for a noted site at
   URL: Automatic opens the site in Basic view instead, unless the site
   loads in full (browser_basic_default_keep_full_page). */
bool browser_basic_default_scripts_off_offer_allowed(
    BrowserBasicFallbackMode mode, const BrowserBasicDefault *state,
    const TilefinchSettings *profile, const char *url);

#endif
