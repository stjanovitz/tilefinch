#include "psp_app_internal.h"
#include "psp_app_validation.h"
#include "tilefinch/runtime_services.h"
#include "tilefinch_compiler.h"

static void glyph_refresh_ui(
    const PspGlyphComponentSession *session, PspUiState *ui)
{
    if (session == NULL || ui == NULL) return;
    PspUiGlyphComponentPhase phase =
        psp_glyph_component_session_installed(
            session, session->operation_pack)
        ? PSP_UI_GLYPH_COMPONENT_READY
        : PSP_UI_GLYPH_COMPONENT_NOT_INSTALLED;
    int progress = -1;
    if (session->installer != NULL
        || (session->operation_initialized
            && (session->install_snapshot.phase == TILEFINCH_UPDATE_INSTALL_ERROR
                || session->install_snapshot.phase == TILEFINCH_UPDATE_INSTALL_CANCELLED))) {
        if (session->install_snapshot.phase == TILEFINCH_UPDATE_INSTALL_ERROR
            || session->install_snapshot.phase
                   == TILEFINCH_UPDATE_INSTALL_CANCELLED) {
            phase = PSP_UI_GLYPH_COMPONENT_ERROR;
        } else if (session->install_snapshot.phase
                       < TILEFINCH_UPDATE_INSTALL_COMPLETE) {
            phase = PSP_UI_GLYPH_COMPONENT_INSTALLING;
            if (session->install_snapshot.bytes_total != 0)
                progress = (int) (
                    session->install_snapshot.bytes_processed * 1000u
                    / session->install_snapshot.bytes_total);
        }
    } else if (session->install_refused) {
        phase = PSP_UI_GLYPH_COMPONENT_ERROR;
    } else if (session->client != NULL) {
        switch (session->client_snapshot.phase) {
            case TILEFINCH_UPDATE_CLIENT_CHECKING:
                phase = PSP_UI_GLYPH_COMPONENT_CHECKING;
                break;
            case TILEFINCH_UPDATE_CLIENT_DOWNLOADING:
            case TILEFINCH_UPDATE_CLIENT_CANCELLING:
                phase = PSP_UI_GLYPH_COMPONENT_DOWNLOADING;
                if (session->client_snapshot.bytes_total != 0)
                    progress = (int) (
                        session->client_snapshot.bytes_received * 1000u
                        / session->client_snapshot.bytes_total);
                break;
            case TILEFINCH_UPDATE_CLIENT_ERROR:
                phase = PSP_UI_GLYPH_COMPONENT_ERROR;
                break;
            default:
                break;
        }
    }
    psp_ui_set_glyph_component(
        ui, session->installed_mask, (uint8_t) session->operation_pack,
        phase, progress);
}

static bool profile_language_uses_pack(
    const TilefinchSettings *profile, TilefinchGlyphPack pack)
{
    TilefinchGlyphPack selected;
    return tilefinch_glyph_pack_for_language(
        tilefinch_settings_glyph_language(profile), &selected) && selected == pack;
}

/* The pack session's paths. A validation run replaying the release's recorded
   responses installs on the real Memory Stick from a host0: program
   (psp_app_validation_glyph.c); every other build uses the process's own. */
#ifdef TILEFINCH_PSP_VALIDATION_LOG
#define GLYPH_PATHS(app) psp_validation_glyph_paths(app)
#define GLYPH_RECORDED(app) psp_validation_glyph_armed(app)
#else
#define GLYPH_PATHS(app) (&(app)->process->install_paths)
#define GLYPH_RECORDED(app) false
#endif

/* ---- In-page language-pack offer (docs/TEXT_BIDI.md#glyph-components) */

typedef struct {
    PspApp *app;
    const FontFace *face;
} GlyphOfferProbe;

static bool glyph_offer_has_glyph(void *opaque, unsigned codepoint)
{
    const GlyphOfferProbe *probe = opaque;
    return font_face_has_codepoint(probe->face, codepoint);
}

/* The session's mask is complete only after a probe; the resolver's few
   stat calls cover a pack installed earlier but not attached this boot.
   Called at most once per page by the offer's page-identity gate. */
static bool glyph_offer_installed(void *opaque, TilefinchGlyphPack pack)
{
    const GlyphOfferProbe *probe = opaque;
    if (psp_glyph_component_session_installed(
            probe->app->browser->glyph_component_session, pack)) return true;
    char resolved[TILEFINCH_INSTALL_PATH_LIMIT];
    return tilefinch_glyph_component_resolve(
        GLYPH_PATHS(probe->app), pack, resolved,
        sizeof(resolved));
}

/* Shows the offer on a settled page that needs it. Ordinary pages leave at
   the census load; a page that qualified costs one URL hash per frame. */
static bool glyph_offer_poll(PspApp *app, PspGlyphComponentSession *session,
                             PspUiState *ui)
{
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    const DocumentGlyphCensus *census = NULL;
    (void) tilefinch_view_glyph_scripts(app->browser->view, &census);
    if (census == NULL || census->offer_mask == 0) return false;
    /* Never over a menu, a loading page, another notice, a game that owns
       the controls, or a running pack operation. Scripted and replayed runs
       have no network to install from, so they never see it, unless the
       replay holds the pack's own recorded download (GLYPH_RECORDED). */
    if (ui->screen != PSP_UI_SCREEN_PAGE || ui->loading
        || ui->toast_frames != 0 || ui->page_fullscreen
        || ui->page_gamepad_capture || ui->captive_portal_active
        || !GLYPH_PATHS(app)->slotted
        || (!GLYPH_RECORDED(app)
            && strcmp(app->process->config.trace, "none") != 0)
        || session->offer_install_pending || session->offer_size_pending
        || psp_glyph_component_session_active(session)
        || tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING))
        return false;
    GlyphOfferProbe probe = {
        .app = app,
        .face = tilefinch_view_chrome_fonts(app->browser->view, false).regular
    };
    if (probe.face == NULL) return false;
    TilefinchGlyphOfferPage page = {
        .url = ui->url,
        .census = census,
        .declined_mask = tilefinch_settings_glyph_offer_declined_mask(
            app->browser->profile),
        .offers_off = !tilefinch_settings_glyph_offers_enabled(
            app->browser->profile),
        .has_glyph = glyph_offer_has_glyph,
        .installed = glyph_offer_installed,
        .opaque = &probe
    };
    TilefinchGlyphPack pack = TILEFINCH_GLYPH_PACK_COUNT;
    if (!tilefinch_glyph_offer_poll(&session->offer, &page, &pack))
        return false;
    psp_ui_show_glyph_offer(ui, (uint8_t) pack);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-offer: offered pack=%u scripts=0x%04x\n",
           (unsigned) pack, (unsigned) census->offer_mask);
#endif
    return true;
#else
    (void) app;
    (void) session;
    (void) ui;
    return false;
#endif
}

/* The client's signed-metadata check, started exactly as the menu's
   download starts it. NULL on success, otherwise the existing notice. */
static const char *glyph_begin_check(PspApp *app,
                                     PspGlyphComponentSession *session,
                                     PspUiState *ui, TilefinchGlyphPack pack)
{
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    char metadata_url[768];
    bool have_url = psp_glyph_component_session_metadata_url(
        pack, metadata_url, sizeof(metadata_url));
    bool network_ready = (GLYPH_RECORDED(app) && have_url)
        || (strcmp(app->process->config.trace, "none") == 0
            && have_url
            && psp_ensure_network_for_navigation(
                   app->network, app->network_lifecycle,
                   (int) app->process->config.network_profile,
                   "GET", metadata_url, false,
                   app->views->frame, ui));
    time_t now = time(NULL);
    if (!network_ready) return "NETWORK NOT READY FOR FONT PACK";
    (void) psp_glyph_component_session_begin_check(
        session, now > 0 ? (uint64_t) now : 0, now > 0);
    return NULL;
#else
    (void) app;
    (void) session;
    (void) ui;
    (void) pack;
    return "LIVE NETWORKING IS NOT IN THIS BUILD";
#endif
}

/* Publishes the confirmation's signed size or failure once known. */
const char *psp_glyph_component_request_pack(PspApp *app, TilefinchGlyphPack pack)
{
    PspGlyphComponentSession *session = app->browser->glyph_component_session;
    if (!psp_glyph_component_session_select_operation(session, app->browser->budget,
            GLYPH_PATHS(app), pack)) {
        const char *reason = psp_glyph_component_session_select_failure(session);
        return reason != NULL ? reason : "SIGNED PACK DOWNLOAD UNAVAILABLE";
    }
    PspGlyphComponentPrimaryResult primary = psp_glyph_component_session_primary(
        session, GLYPH_PATHS(app), app->browser->view);
    if (primary == PSP_GLYPH_COMPONENT_PRIMARY_CHECK_REQUIRED)
        return glyph_begin_check(app, session, &app->process->presentation.ui, pack);
    return NULL;
}

static bool glyph_offer_size_track(PspGlyphComponentSession *session,
                                   PspUiState *ui)
{
    if (!session->offer_size_pending) return false;
    TilefinchGlyphPack pack = session->offer_install_pack;
    uint8_t showing = 0;
    if (!psp_ui_glyph_offer_confirming(ui, &showing)
        || showing != (uint8_t) pack) {
        session->offer_size_pending = false;
        return false;
    }
    uint64_t bytes = 0;
    const char *message = NULL;
    switch (psp_glyph_component_session_size(
                session, pack, &bytes, &message)) {
        case PSP_GLYPH_COMPONENT_SIZE_CHECKING:
            return false;
        case PSP_GLYPH_COMPONENT_SIZE_READY:
            psp_ui_set_glyph_offer_size(ui, (uint8_t) pack, bytes);
            break;
        case PSP_GLYPH_COMPONENT_SIZE_FAILED:
        case PSP_GLYPH_COMPONENT_SIZE_NONE:
            psp_ui_set_glyph_offer_error(ui, (uint8_t) pack, message);
            /* The confirmation shows it; no toast repeats it. */
            (void) psp_glyph_component_session_take_failure(session);
            break;
    }
    session->offer_size_pending = false;
    return true;
}

static void glyph_offer_answer(PspApp *app,
                               PspGlyphComponentSession *session,
                               PspUiState *ui, const PspUiIntent *intent,
                               uint64_t now_us)
{
    TilefinchGlyphPack pack = (TilefinchGlyphPack) intent->glyph_component_pack;
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    if (spec == NULL) return;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-offer: answer=%u pack=%u\n",
           (unsigned) intent->glyph_offer_answer, (unsigned) pack);
#endif
    switch ((PspUiGlyphOfferAnswer) intent->glyph_offer_answer) {
        case PSP_UI_GLYPH_OFFER_CONFIRM: {
            /* Verify the signed metadata for its size; stop there. */
            session->offer_install_pack = pack;
            if (!psp_glyph_component_session_prepare_size_check(
                    session, app->browser->budget,
                    GLYPH_PATHS(app), pack)) {
                /* NULL here is the confirmation's own generic notice. */
                psp_ui_set_glyph_offer_error(
                    ui, (uint8_t) pack,
                    psp_glyph_component_session_select_failure(session));
                break;
            }
            session->offer_size_pending = true;
            if (psp_glyph_component_session_size(session, pack, NULL, NULL)
                    == PSP_GLYPH_COMPONENT_SIZE_READY) break;
            const char *failure = glyph_begin_check(app, session, ui, pack);
            if (failure != NULL) {
                session->offer_size_pending = false;
                psp_ui_set_glyph_offer_error(ui, (uint8_t) pack, failure);
            }
            break;
        }
        case PSP_UI_GLYPH_OFFER_CANCEL:
            if (session->offer_size_pending
                && psp_glyph_component_session_size(
                       session, pack, NULL, NULL)
                       == PSP_GLYPH_COMPONENT_SIZE_CHECKING)
                (void) psp_glyph_component_session_cancel(session);
            session->offer_size_pending = false;
            break;
        case PSP_UI_GLYPH_OFFER_INSTALL: {
            /* The second X. The same intent carries
               glyph_component_primary_requested, so the menu's own download,
               verification and Memory Stick install run below, with their
               space checks and refusal messages. */
            session->offer_size_pending = false;
            session->offer_install_pending = true;
            session->offer_install_pack = pack;
            /* Pack name, then state: two whole catalog lines. */
            char status[PSP_UI_STATUS_CAPACITY];
            snprintf(status, sizeof(status), "%s\n%s", spec->label,
                     "Downloading...");
            psp_ui_show_status(ui, status, 240);
            break;
        }
        case PSP_UI_GLYPH_OFFER_NEVER:
            tilefinch_settings_set_glyph_offer_declined_mask(
                app->browser->profile,
                (uint16_t) (tilefinch_settings_glyph_offer_declined_mask(
                                app->browser->profile)
                            | (1u << (unsigned) pack)));
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, now_us);
            psp_ui_show_status(ui, "Won't ask again. Install later from:\n"
                                   "Settings > Appearance > Language & emoji",
                               300);
            break;
        case PSP_UI_GLYPH_OFFER_NONE:
            break;
    }
}

/* Text measured against blank cells needs new advances, not only a repaint. */
static bool glyph_relayout_page(PspApp *app, PspUiState *ui)
{
    char entry_buffer[TILEFINCH_URL_CAPACITY];
    const char *entry_url = tilefinch_view_current_url(
        app->browser->view, entry_buffer, sizeof(entry_buffer));
    bool relaid = entry_url != NULL && psp_set_presentation_css(
        app->browser->view, ui, app->browser->profile,
        ui->reader_mode || ui->basic_mode, entry_url,
        ui->page_font_percent, true);
    if (relaid) (void) psp_engine_views_refresh(app->views, app->browser->view);
    return relaid;
}

/* A retired install or removal detached every runtime pack. Put back the
   selected language and emoji, attach installed packs for the page, and
   relayout in place. */
static bool glyph_restore_runtime(PspApp *app,
                                  PspGlyphComponentSession *session,
                                  PspUiState *ui, uint16_t scripts)
{
    if (!psp_glyph_component_session_reattach(
            session, app->browser->budget, GLYPH_PATHS(app),
            tilefinch_settings_glyph_language(app->browser->profile),
            psp_ui_language_glyphs(app->browser->profile),
            tilefinch_settings_color_emoji(app->browser->profile), scripts,
            app->browser->view)) return false;
    return glyph_relayout_page(app, ui);
}

static void glyph_install_finish(PspApp *app,
                                 PspGlyphComponentSession *session,
                                 PspUiState *ui)
{
    TilefinchGlyphPack pack = session->operation_pack;
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    bool from_offer = session->offer_install_pending
        && session->offer_install_pack == pack;
    bool activated = session->installer == NULL;
    uint16_t scripts = tilefinch_view_glyph_scripts(app->browser->view, NULL);
    if (from_offer && activated && spec != NULL) scripts = spec->page_scripts;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    uint64_t restore_started_us = tilefinch_platform_monotonic_time_us();
#endif
    bool relaid = glyph_restore_runtime(app, session, ui, scripts);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-stage: reattach-relayout ms=%u relaid=%u "
           "attached=0x%04x\n",
           (unsigned) ((tilefinch_platform_monotonic_time_us()
                        - restore_started_us) / 1000u),
           relaid ? 1u : 0u, (unsigned) session->attached_mask);
#endif
    bool attached = spec != NULL
        && (session->attached_mask & (1u << (unsigned) pack)) != 0;
    /* A failed/cancelled installer remains for its own error/retry UI. Pack
       restoration still refreshes metrics, but cannot report install success. */
    if (!activated) return;
    if (from_offer) session->offer_install_pending = false;
    char status[PSP_UI_STATUS_CAPACITY];
    if (!attached) {
        snprintf(status, sizeof(status), "%s", "FONT PACK READY AFTER RESTART");
    } else {
        snprintf(status, sizeof(status), "%s\n%s", spec->label,
                 psp_glyph_component_installed_status(pack, relaid));
    }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-component: installed pack=%u offer=%u "
           "attached=0x%04x\n", (unsigned) pack, from_offer ? 1u : 0u,
           (unsigned) session->attached_mask);
#endif
    psp_ui_show_status(ui, status, 240);
}

/* Follows an offer-started operation to its end. Progress never displaces
   another notice; a failure shows the operation's own message. */
static bool glyph_offer_track(PspGlyphComponentSession *session,
                              PspUiState *ui)
{
    if (!session->offer_install_pending) return false;
    TilefinchGlyphPack pack = session->offer_install_pack;
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    if (spec == NULL) {
        session->offer_install_pending = false;
        return false;
    }
    if (psp_glyph_component_session_installed(session, pack)) {
        session->offer_install_pending = false;
        return false;
    }
    /* Pack name, then the menu row's own words: "Downloading 45%" is the
       catalog's "Downloading" with its count kept (psp_ui.c draw_toast). */
    char status[PSP_UI_STATUS_CAPACITY];
    int family = snprintf(status, sizeof(status), "%s\n", spec->label);
    if (psp_glyph_component_session_active(session)) {
        /* glyph_refresh_ui() has already published phase and per-mille
           progress for the menu row; the toast reads the same state. */
        unsigned progress = ui->glyph_component_progress_plus_one == 0 ? 0u
            : ((unsigned) ui->glyph_component_progress_plus_one - 1u) / 10u;
        switch ((PspUiGlyphComponentPhase) ui->glyph_component_phase) {
            case PSP_UI_GLYPH_COMPONENT_DOWNLOADING:
                snprintf(status + family, sizeof(status) - (size_t) family,
                         "%s %u%%", "Downloading", progress);
                break;
            case PSP_UI_GLYPH_COMPONENT_INSTALLING:
                snprintf(status + family, sizeof(status) - (size_t) family,
                         "%s %u%%", "Installing", progress);
                break;
            default:
                snprintf(status + family, sizeof(status) - (size_t) family,
                         "%s", "Checking...");
                break;
        }
        psp_ui_keep_progress_status(ui, status, (size_t) family, 240);
        return true;
    }
    /* Not installed and nothing running: refused, offline, failed or
       cancelled. Offline already raised the menu path's own notice. */
    session->offer_install_pending = false;
    const char *message = psp_glyph_component_session_take_failure(session);
    if (message == NULL && session->operation_initialized
        && session->install_snapshot.phase
               == TILEFINCH_UPDATE_INSTALL_CANCELLED)
        message = session->install_snapshot.message;
    if (message != NULL && message[0] != '\0')
        psp_ui_show_status(ui, message, 240);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-offer: install-ended pack=%u message=\"%s\"\n",
           (unsigned) pack, message == NULL ? "" : message);
#endif
    return true;
}

/* Every route ends here: the menu row can only say "Try again", so the reason
   an operation failed is shown once, as the offer's install has always done. */
static bool glyph_failure_report(PspGlyphComponentSession *session,
                                 PspUiState *ui)
{
    const char *failure = psp_glyph_component_session_take_failure(session);
    if (failure == NULL) return false;
    psp_ui_show_status(ui, failure, 240);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-glyph-component: failed pack=%u message=\"%s\"\n",
           (unsigned) session->operation_pack, failure);
#endif
    return true;
}

/* Out of line: this runs every frame but does work once per script. */
static TILEFINCH_OUT_OF_LINE bool glyph_lazy_attach(
    PspApp *app, PspGlyphComponentSession *session, PspUiState *ui)
{
    bool attached = psp_glyph_component_session_attach_hinted(
        session, GLYPH_PATHS(app),
        tilefinch_view_glyph_scripts(app->browser->view, NULL),
        app->browser->view);
    /* The page was measured before the pack it uses arrived. */
    if (attached) {
        (void) glyph_relayout_page(app, ui);
        return true;
    }
    /* Captions can use a script the page does not, which needs no relayout:
       the player's own text is measured as it is drawn. */
    return psp_active_media != NULL
        && psp_glyph_component_session_attach_hinted(
            session, GLYPH_PATHS(app),
            psp_active_media->caption_glyph_scripts, NULL);
}

/* What a page dialog changed while page script held the engine; the next
   frame tells the engine (psp_glyph_component_dialog_glyphs). */
static bool glyph_dialog_attached;
static bool glyph_dialog_payloads;

bool psp_glyph_component_dialog_glyphs(
    PspApp *app, const char *message, const char *value)
{
    if (app == NULL || app->browser == NULL
        || app->browser->glyph_component_session == NULL) return false;
    PspGlyphComponentSession *session = app->browser->glyph_component_session;
    uint16_t scripts = 0;
    if (message != NULL)
        scripts |= tilefinch_text_glyph_scripts(message, strlen(message));
    if (value != NULL)
        scripts |= tilefinch_text_glyph_scripts(value, strlen(value));
    bool changed = false;
    if (scripts != 0 && psp_glyph_component_session_attach_hinted(
            session, GLYPH_PATHS(app), scripts, NULL)) {
        glyph_dialog_attached = true;
        changed = true;
    }
    if (psp_glyph_component_session_pump_runtime(session, NULL)) {
        glyph_dialog_payloads = true;
        changed = true;
    }
    return changed;
}

bool psp_glyph_component_handle_frame(
    PspApp *app, const PspUiIntent *intent, uint64_t now_us)
{
    if (app == NULL || app->process == NULL || app->browser == NULL
        || app->browser->glyph_component_session == NULL
        || app->browser->profile == NULL || intent == NULL) return false;
    if (psp_captive_portal_active(app->interactive)) return false;
    PspGlyphComponentSession *session =
        app->browser->glyph_component_session;
    PspUiState *ui = &app->process->presentation.ui;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    uint16_t attached_before_hint = session->attached_mask;
#endif
    bool visual_changed = false;
    if (glyph_dialog_attached) {
        glyph_dialog_attached = false;
        visual_changed |= tilefinch_view_glyph_update(
            app->browser->view, TILEFINCH_GLYPH_ATTACH);
    }
    if (glyph_dialog_payloads) {
        glyph_dialog_payloads = false;
        visual_changed |= tilefinch_view_glyph_update(
            app->browser->view, TILEFINCH_GLYPH_PAYLOAD);
    }
    visual_changed |= glyph_lazy_attach(app, session, ui);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (session->attached_mask != attached_before_hint) {
        printf("tilefinch-glyph-component: lazy-attached=0x%04x "
               "total=0x%04x\n",
               (unsigned) (session->attached_mask &
                           (uint16_t) ~attached_before_hint),
               (unsigned) session->attached_mask);
    }
#endif
    visual_changed = psp_glyph_component_session_pump_runtime(
        session, app->browser->view) || visual_changed;

    if (intent->glyph_component_probe_requested) {
        psp_glyph_component_session_probe(
            session, GLYPH_PATHS(app));
        glyph_refresh_ui(session, ui);
        visual_changed = true;
    }

    if (intent->glyph_offer_answer != PSP_UI_GLYPH_OFFER_NONE) {
        glyph_offer_answer(app, session, ui, intent, now_us);
        visual_changed = true;
    }

    TilefinchGlyphPack requested =
        intent->glyph_component_pack < TILEFINCH_GLYPH_PACK_COUNT
        ? (TilefinchGlyphPack) intent->glyph_component_pack
        : TILEFINCH_GLYPH_PACK_JAPANESE;
    if (intent->glyph_component_remove_requested) {
        /* The saved and the running interface language both keep theirs. */
        TilefinchGlyphPack ui_pack;
        bool needed = psp_ui_language_pack(
                tilefinch_settings_ui_language(app->browser->profile), &ui_pack)
            && requested == ui_pack;
        needed |= psp_ui_language_pack(
                tilefinch_ui_translation_bound_language(), &ui_pack)
            && requested == ui_pack;
        if (needed) {
            psp_ui_show_status(ui, "SELECT ENGLISH UI AND RESTART BEFORE REMOVING THIS PACK", 240);
            return true;
        }
        bool selection_changed = false;
        BrowserGlyphLanguage previous_language =
            tilefinch_settings_glyph_language(app->browser->profile);
        bool previous_emoji =
            tilefinch_settings_color_emoji(app->browser->profile);
        if (profile_language_uses_pack(app->browser->profile, requested)) {
            tilefinch_settings_set_glyph_language(
                app->browser->profile, BROWSER_GLYPH_LANGUAGE_EMBEDDED);
            ui->glyph_language = BROWSER_GLYPH_LANGUAGE_EMBEDDED;
            selection_changed = true;
        }
        if (requested == TILEFINCH_GLYPH_PACK_COLOR_EMOJI
            && previous_emoji) {
            tilefinch_settings_set_color_emoji(app->browser->profile, false);
            ui->color_emoji = false;
            selection_changed = true;
        }
        if (selection_changed) {
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, now_us);
        }
        bool preference_saved = !selection_changed
            || psp_profile_store_flush(&app->browser->profile_store);
        if (!preference_saved) {
            tilefinch_settings_set_glyph_language(
                app->browser->profile, previous_language);
            tilefinch_settings_set_color_emoji(
                app->browser->profile, previous_emoji);
            ui->glyph_language = previous_language;
            ui->color_emoji = previous_emoji;
            psp_profile_store_mark_dirty(
                &app->browser->profile_store, now_us);
        }
        bool removed = preference_saved
            && psp_glyph_component_session_remove(
                session, GLYPH_PATHS(app), requested,
                app->browser->view);
        if (preference_saved)
            (void) glyph_restore_runtime(
                app, session, ui,
                tilefinch_view_glyph_scripts(app->browser->view, NULL));
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        printf("tilefinch-glyph-component: remove pack=%u result=%s "
               "selection=%u\n",
               (unsigned) requested, removed ? "ok" : "failed",
               (unsigned) tilefinch_settings_glyph_language(
                   app->browser->profile));
#endif
        psp_ui_show_status(
            ui, removed ? "PACK REMOVED - EMBEDDED FALLBACK ACTIVE"
                        : "FONT PACK COULD NOT BE REMOVED",
            240);
        glyph_refresh_ui(session, ui);
        visual_changed = true;
    }

    if (intent->glyph_component_cancel_requested) {
        if (!psp_glyph_component_session_cancel(session))
            psp_ui_show_status(ui, "FONT PACK IS FINISHING SAFELY", 180);
        visual_changed = true;
    }

    if (intent->glyph_component_primary_requested) {
        bool selected = session->operation_initialized
            && session->operation_pack == requested;
        if (!selected && !psp_glyph_component_session_select_operation(
                session, app->browser->budget,
                GLYPH_PATHS(app), requested)) {
            psp_ui_set_glyph_component(
                ui, session->installed_mask, (uint8_t) requested,
                PSP_UI_GLYPH_COMPONENT_ERROR, -1);
            const char *reason =
                psp_glyph_component_session_select_failure(session);
            psp_ui_show_status(
                ui, reason != NULL ? reason : "SIGNED PACK DOWNLOAD UNAVAILABLE",
                240);
        } else {
            PspGlyphComponentPrimaryResult primary =
                psp_glyph_component_session_primary(
                    session, GLYPH_PATHS(app),
                    app->browser->view);
            if (primary == PSP_GLYPH_COMPONENT_PRIMARY_CHECK_REQUIRED) {
                const char *failure =
                    glyph_begin_check(app, session, ui, requested);
                if (failure != NULL) psp_ui_show_status(ui, failure, 240);
            }
        }
        glyph_refresh_ui(session, ui);
        visual_changed = true;
    }

    if (session->operation_initialized) {
        (void) psp_glyph_component_session_pump_operation(
            session, GLYPH_PATHS(app), app->browser->view);
        glyph_refresh_ui(session, ui);
        visual_changed |= (ui->screen == PSP_UI_SCREEN_GLYPH_OPTIONS
                           || ui->screen == PSP_UI_SCREEN_GLYPH_OFFER)
            && psp_glyph_component_session_active(session);
    }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    psp_validation_glyph_stage(app, session);
#endif
    if (session->reattach_pending) {
        glyph_install_finish(app, session, ui);
        glyph_refresh_ui(session, ui);
        visual_changed = true;
    }
    visual_changed |= glyph_offer_size_track(session, ui);
    visual_changed |= glyph_offer_track(session, ui);
    visual_changed |= glyph_failure_report(session, ui);
    if (glyph_offer_poll(app, session, ui)) visual_changed = true;
    return visual_changed;
}
