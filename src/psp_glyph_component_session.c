#include "tilefinch/psp_glyph_component_session.h"
#include "tilefinch/font.h"
#include "tilefinch/runtime_types.h"

#include <stdio.h>
#include <string.h>

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Into the validation report with the app's lines, not the PSP's stdout. */
#include "tilefinch/psp_log.h"
#define printf psp_log_printf
#endif

#define GLYPH_COMPONENT_IO_UNIT (16u * 1024u)

#ifndef TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER
#define TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER "stjanovitz"
#endif
#ifndef TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME
#define TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME "tilefinch-models"
#endif

#ifdef TILEFINCH_GLYPH_SESSION_TEST_SEAM
bool (*psp_glyph_component_session_test_identity)(
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack) = NULL;
void (*psp_glyph_component_session_test_client)(
    TilefinchUpdateClientSnapshot *snapshot) = NULL;
#endif

static void client_snapshot_refresh(PspGlyphComponentSession *session)
{
    (void) tilefinch_update_client_snapshot(
        session->client, &session->client_snapshot);
#ifdef TILEFINCH_GLYPH_SESSION_TEST_SEAM
    if (psp_glyph_component_session_test_client != NULL)
        psp_glyph_component_session_test_client(&session->client_snapshot);
#endif
}

static uint16_t pack_bit(TilefinchGlyphPack pack)
{
    return (unsigned) pack < TILEFINCH_GLYPH_PACK_COUNT
        ? (uint16_t) (1u << (unsigned) pack) : 0;
}

static bool ensure_root(PspGlyphComponentSession *session)
{
    if (session->root_ready) return true;
    session->root_ready = tilefinch_update_embedded_root(&session->root);
    return session->root_ready;
}

/* An installed generation's signed identity. Host tests that compile this
   file with TILEFINCH_GLYPH_SESSION_TEST_SEAM may substitute the check so
   unsigned fixture packs exercise the real resolve/attach path; shipped
   builds have no such hook. */
static bool installed_identity(
    PspGlyphComponentSession *session, const TilefinchInstallPaths *paths,
    TilefinchGlyphPack pack)
{
    if ((unsigned) pack >= TILEFINCH_GLYPH_PACK_COUNT) return false;
    session->installed_sequences[pack] = 0;
#ifdef TILEFINCH_GLYPH_SESSION_TEST_SEAM
    if (psp_glyph_component_session_test_identity != NULL) {
        bool installed = psp_glyph_component_session_test_identity(paths, pack);
        session->installed_sequences[pack] = installed ? 1 : 0;
        return installed;
    }
#endif
    uint64_t sequence = 0;
    uint8_t digest[32];
    bool installed = session->budget != NULL && ensure_root(session)
        && tilefinch_glyph_component_installed_identity(
               session->budget, paths, pack, &session->root,
               &sequence, digest);
    if (installed) session->installed_sequences[pack] = sequence;
    return installed;
}

static bool pack_signed_and_resolved(
    PspGlyphComponentSession *session, const TilefinchInstallPaths *paths,
    TilefinchGlyphPack pack, char path[TILEFINCH_INSTALL_PATH_LIMIT])
{
    if (session == NULL || (unsigned) pack >= TILEFINCH_GLYPH_PACK_COUNT)
        return false;
#ifdef TILEFINCH_GLYPH_SESSION_TEST_SEAM
    if (psp_glyph_component_session_test_identity != NULL) {
        return installed_identity(session, paths, pack)
            && tilefinch_glyph_component_resolve(
                   paths, pack, path, TILEFINCH_INSTALL_PATH_LIMIT);
    }
#endif
    session->installed_sequences[pack] = 0;
    uint64_t sequence = 0;
    uint8_t digest[32];
    bool verified = session->budget != NULL && ensure_root(session)
        && tilefinch_glyph_component_resolve_verified(
               session->budget, paths, pack, &session->root,
               &sequence, digest, NULL, path, TILEFINCH_INSTALL_PATH_LIMIT);
    if (verified) session->installed_sequences[pack] = sequence;
    return verified;
}

static bool attach_pack(
    PspGlyphComponentSession *session, const TilefinchInstallPaths *paths,
    TilefinchGlyphPack pack)
{
    uint16_t bit = pack_bit(pack);
    if (bit == 0 || (session->attached_mask & bit) != 0) return bit != 0;
    if (session->provider == NULL
        || tilefinch_glyph_provider_pack_count(session->provider)
               >= TILEFINCH_GLYPH_COMPONENT_PACK_LIMIT) return false;
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    char path[TILEFINCH_INSTALL_PATH_LIMIT];
    if (spec == NULL
        || !pack_signed_and_resolved(session, paths, pack, path)) return false;
    session->installed_mask |= pack_bit(pack);
    if (!tilefinch_glyph_provider_attach(
            session->provider, path, spec->id)) return false;
    session->attached_mask |= pack_bit(pack);
    return true;
}

static bool ensure_provider(PspGlyphComponentSession *session)
{
    if (session == NULL || session->budget == NULL) return false;
    if (session->provider != NULL) return true;
    session->provider = tilefinch_glyph_provider_create(session->budget);
    if (session->provider == NULL) return false;
    if (!font_optional_glyph_provider_install(session->provider)) {
        tilefinch_glyph_provider_destroy(session->provider);
        session->provider = NULL;
        return false;
    }
    return true;
}

static bool installer_owns_runtime(const PspGlyphComponentSession *session)
{
    return session->installer != NULL
        && session->install_snapshot.phase < TILEFINCH_UPDATE_INSTALL_COMPLETE;
}

bool psp_glyph_component_session_attach_selected(
    PspGlyphComponentSession *session, Budget *budget,
    const TilefinchInstallPaths *paths, BrowserGlyphLanguage language,
    BrowserGlyphLanguage interface_language, bool color_emoji)
{
    if (session == NULL || budget == NULL || paths == NULL) return false;
    /* Kept even when boot attaches nothing: lazy attach and the menu probe
       allocate from it, including after an unslotted (host0) boot whose
       validation replay later supplies slotted paths. */
    session->budget = budget;
    if (!paths->slotted || session->provider != NULL
        || installer_owns_runtime(session)) return false;
    TilefinchGlyphPack regional = TILEFINCH_GLYPH_PACK_JAPANESE;
    TilefinchGlyphPack interface = TILEFINCH_GLYPH_PACK_JAPANESE;
    bool have_regional = tilefinch_glyph_pack_for_language(
        (unsigned) language, &regional);
    bool have_interface = tilefinch_glyph_pack_for_language(
            (unsigned) interface_language, &interface)
        && !(have_regional && interface == regional);
    if (!have_regional && !have_interface && !color_emoji) return true;
    session->provider = tilefinch_glyph_provider_create(budget);
    if (session->provider == NULL) return false;
    /* The page selection precedes the interface language's pack, so a
       Japanese reader's Han keeps Japanese forms under a Chinese UI. */
    if (have_regional) (void) attach_pack(session, paths, regional);
    if (have_interface) (void) attach_pack(session, paths, interface);
    if (color_emoji)
        (void) attach_pack(session, paths, TILEFINCH_GLYPH_PACK_COLOR_EMOJI);
    if (tilefinch_glyph_provider_pack_count(session->provider) == 0) {
        tilefinch_glyph_provider_destroy(session->provider);
        session->provider = NULL;
        return true;
    }
    if (!font_optional_glyph_provider_install(session->provider)) {
        tilefinch_glyph_provider_destroy(session->provider);
        session->provider = NULL;
        session->attached_mask = 0;
        return false;
    }
    return true;
}

bool psp_glyph_component_session_attach_deferred(
    PspGlyphComponentSession *session,
    const TilefinchInstallPaths *paths, BrowserGlyphLanguage language,
    bool color_emoji)
{
    if (session == NULL || paths == NULL || !paths->slotted
        || session->budget == NULL || installer_owns_runtime(session))
        return false;
    TilefinchGlyphPack regional = TILEFINCH_GLYPH_PACK_JAPANESE;
    bool need_regional = tilefinch_glyph_pack_for_language(
            (unsigned) language, &regional)
        && (session->attached_mask & pack_bit(regional)) == 0;
    bool need_emoji = color_emoji
        && (session->attached_mask
            & pack_bit(TILEFINCH_GLYPH_PACK_COLOR_EMOJI)) == 0;
    if (!need_regional && !need_emoji) return false;
    uint16_t before = session->attached_mask;
    if (!ensure_provider(session)) return false;
    if (need_regional) (void) attach_pack(session, paths, regional);
    if (need_emoji)
        (void) attach_pack(session, paths, TILEFINCH_GLYPH_PACK_COLOR_EMOJI);
    if (session->attached_mask == before) {
        if (tilefinch_glyph_provider_pack_count(session->provider) == 0) {
            (void) font_optional_glyph_provider_uninstall(session->provider);
            tilefinch_glyph_provider_destroy(session->provider);
            session->provider = NULL;
        }
        return false;
    }
    return true;
}

bool psp_glyph_component_session_attach_hinted(
    PspGlyphComponentSession *session,
    const TilefinchInstallPaths *paths, uint16_t script_mask,
    TilefinchView *view)
{
    if (session == NULL || paths == NULL || !paths->slotted
        || installer_owns_runtime(session)
        || script_mask == 0
        || (script_mask & (uint16_t) ~session->lazy_processed_script_mask) == 0
        || session->lazy_attached_count
               >= TILEFINCH_GLYPH_COMPONENT_LAZY_LANGUAGE_LIMIT) {
        return false;
    }
    /* The catalog names each pack's scripts. Kana and Hangul are
       unambiguous regional hints; bare Han cannot distinguish Simplified
       from Traditional Chinese, so both Chinese packs list it and neither
       Japanese nor Korean spends one of the two lazy slots on it. */
    uint16_t requested = 0;
    for (TilefinchGlyphPack pack = 0; pack < TILEFINCH_GLYPH_PACK_COUNT;
         pack++) {
        const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
        if (spec != NULL && (spec->page_scripts & script_mask) != 0)
            requested |= pack_bit(pack);
    }
    requested &= (uint16_t) ~(session->attached_mask
                             | session->lazy_attempted_mask
                             | pack_bit(TILEFINCH_GLYPH_PACK_COLOR_EMOJI));
    _Static_assert(TILEFINCH_GLYPH_PACK_COUNT == 11u,
                   "list a new language pack in the lazy preference");
    static const TilefinchGlyphPack preference[] = {
        TILEFINCH_GLYPH_PACK_ARABIC,
        TILEFINCH_GLYPH_PACK_HEBREW,
        TILEFINCH_GLYPH_PACK_DEVANAGARI,
        TILEFINCH_GLYPH_PACK_BENGALI_ASSAMESE,
        TILEFINCH_GLYPH_PACK_CYRILLIC,
        TILEFINCH_GLYPH_PACK_LATIN_EXTENDED,
        TILEFINCH_GLYPH_PACK_JAPANESE,
        TILEFINCH_GLYPH_PACK_KOREAN,
        TILEFINCH_GLYPH_PACK_CHINESE_SIMPLIFIED,
        TILEFINCH_GLYPH_PACK_CHINESE_TRADITIONAL
    };
    for (size_t at = 0; at < sizeof(preference) / sizeof(preference[0]);
         at++) {
        TilefinchGlyphPack pack = preference[at];
        uint16_t bit = pack_bit(pack);
        if ((requested & bit) == 0) continue;
        /* One attempted metadata resolution per frame keeps Memory Stick
           access out of the parser and bounded under missing-pack pages. */
        session->lazy_attempted_mask |= bit;
        bool provider_ready = ensure_provider(session);
        bool attached = provider_ready
            && attach_pack(session, paths, pack);
        if (!attached) {
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            printf("tilefinch-glyph-component: lazy-miss pack=%u "
                   "scripts=0x%04x provider=%u\n",
                   (unsigned) pack, (unsigned) script_mask,
                   provider_ready ? 1u : 0u);
#endif
            return false;
        }
        session->lazy_attached_count++;
        if (view != NULL)
            (void) tilefinch_view_glyph_update(view, TILEFINCH_GLYPH_ATTACH);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        printf("tilefinch-glyph-component: lazy-attach pack=%u "
               "scripts=0x%04x attached=0x%04x\n",
               (unsigned) pack, (unsigned) script_mask,
               (unsigned) session->attached_mask);
#endif
        return true;
    }
    session->lazy_processed_script_mask |= script_mask;
    return false;
}

static void deactivate_runtime(
    PspGlyphComponentSession *session, TilefinchView *view)
{
    if (session == NULL || session->provider == NULL) return;
    (void) font_optional_glyph_provider_uninstall(session->provider);
    tilefinch_glyph_provider_destroy(session->provider);
    session->provider = NULL;
    session->attached_mask = 0;
    session->lazy_attempted_mask = 0;
    session->lazy_processed_script_mask = 0;
    session->lazy_attached_count = 0;
    session->runtime_changed = true;
    if (view != NULL)
        (void) tilefinch_view_glyph_update(view, TILEFINCH_GLYPH_ATTACH);
}

void psp_glyph_component_session_detach_runtime(
    PspGlyphComponentSession *session, TilefinchView *view)
{
    deactivate_runtime(session, view);
}

void psp_glyph_component_session_destroy(PspGlyphComponentSession *session)
{
    if (session == NULL) return;
    if (session->provider != NULL) {
        (void) font_optional_glyph_provider_uninstall(session->provider);
        tilefinch_glyph_provider_destroy(session->provider);
    }
    tilefinch_glyph_component_install_destroy(session->installer);
    tilefinch_update_client_destroy(session->client);
    memset(session, 0, sizeof(*session));
}

bool psp_glyph_component_session_pump_runtime(
    PspGlyphComponentSession *session, TilefinchView *view)
{
    if (session == NULL || session->provider == NULL) return false;
    bool changed = false;
    size_t bytes = 0;
    if (!tilefinch_glyph_provider_pump(
            session->provider, GLYPH_COMPONENT_IO_UNIT,
            &changed, &bytes)) return false;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (bytes != 0 || changed)
        printf("tilefinch-glyph-component: runtime-read=%u changed=%u\n",
               (unsigned) bytes, changed ? 1u : 0u);
#else
    (void) bytes;
#endif
    if (changed && view != NULL)
        (void) tilefinch_view_glyph_update(view, TILEFINCH_GLYPH_PAYLOAD);
    return changed;
}

void psp_glyph_component_session_probe(
    PspGlyphComponentSession *session, const TilefinchInstallPaths *paths)
{
    if (session == NULL || paths == NULL) return;
    session->installed_mask = 0;
    memset(session->installed_sequences, 0, sizeof(session->installed_sequences));
    session->lazy_attempted_mask = 0;
    session->lazy_processed_script_mask = 0;
    if (session->budget == NULL) return;
    for (TilefinchGlyphPack pack = 0;
         pack < TILEFINCH_GLYPH_PACK_COUNT; pack++) {
        if (installed_identity(session, paths, pack))
            session->installed_mask |= pack_bit(pack);
    }
}

bool psp_glyph_component_session_installed(
    const PspGlyphComponentSession *session, TilefinchGlyphPack pack)
{
    return session != NULL
        && (session->installed_mask & pack_bit(pack)) != 0;
}

bool psp_glyph_component_session_installed_at_least(
    const PspGlyphComponentSession *session, TilefinchGlyphPack pack,
    uint64_t minimum_sequence)
{
    return psp_glyph_component_session_installed(session, pack)
        && session->installed_sequences[pack] >= minimum_sequence;
}

bool psp_glyph_component_session_metadata_url(
    TilefinchGlyphPack pack, char *output, size_t capacity)
{
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    if (spec == NULL || output == NULL || capacity == 0) return false;
    int written = snprintf(
        output, capacity,
        "https://github.com/%s/%s/releases/latest/download/%s",
        TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER,
        TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME,
        spec->metadata_asset);
    return written > 0 && (size_t) written < capacity;
}

static void clear_operation(PspGlyphComponentSession *session)
{
    tilefinch_glyph_component_install_destroy(session->installer);
    tilefinch_update_client_destroy(session->client);
    session->installer = NULL;
    session->client = NULL;
    session->operation_initialized = false;
    session->auto_install = false;
    session->install_refused = false;
    session->download_folder_failed = false;
    session->failure_reported = false;
    memset(&session->client_snapshot, 0, sizeof(session->client_snapshot));
    memset(&session->install_snapshot, 0, sizeof(session->install_snapshot));
}

static void finish_activated_install(
    PspGlyphComponentSession *session, const TilefinchInstallPaths *paths)
{
    if (session == NULL) return;
    tilefinch_glyph_component_install_destroy(session->installer);
    tilefinch_update_client_destroy(session->client);
    session->installer = NULL;
    session->client = NULL;
    session->operation_initialized = false;
    session->auto_install = false;
    psp_glyph_component_session_probe(session, paths);
    /* The install detached every runtime pack (deactivate_runtime); the
       caller re-attaches with the current selection on its next pass. */
    session->reattach_pending = true;
}

bool psp_glyph_component_session_reattach(
    PspGlyphComponentSession *session, Budget *budget,
    const TilefinchInstallPaths *paths, BrowserGlyphLanguage language,
    BrowserGlyphLanguage interface_language, bool color_emoji,
    uint16_t script_mask, TilefinchView *view)
{
    if (session == NULL || !session->reattach_pending
        || installer_owns_runtime(session)) return false;
    session->reattach_pending = false;
    uint16_t before = session->attached_mask;
    if (session->provider == NULL)
        (void) psp_glyph_component_session_attach_selected(
            session, budget, paths, language, interface_language,
            color_emoji);
    /* At most two lazy additions; each call attempts one pack. */
    for (unsigned attempt = 0;
         script_mask != 0
         && attempt < TILEFINCH_GLYPH_COMPONENT_LAZY_LANGUAGE_LIMIT;
         attempt++) {
        if (!psp_glyph_component_session_attach_hinted(
                session, paths, script_mask, view)) break;
    }
    if (session->attached_mask != before && view != NULL)
        (void) tilefinch_view_glyph_update(view, TILEFINCH_GLYPH_ATTACH);
    return true;
}

bool psp_glyph_component_session_prepare_size_check(
    PspGlyphComponentSession *session, Budget *budget,
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack)
{
    if (session == NULL || psp_glyph_component_session_active(session))
        return false;
    bool selected = session->operation_initialized
        && session->operation_pack == pack && session->installer == NULL;
    if (!selected && !psp_glyph_component_session_select_operation(
            session, budget, paths, pack)) return false;
    /* Stop at AVAILABLE: only the confirmation's second X downloads. */
    session->auto_install = false;
    client_snapshot_refresh(session);
    return true;
}

PspGlyphComponentSizeState psp_glyph_component_session_size(
    const PspGlyphComponentSession *session, TilefinchGlyphPack pack,
    uint64_t *bytes, const char **message)
{
    if (bytes != NULL) *bytes = 0;
    if (message != NULL) *message = "";
    if (session == NULL || !session->operation_initialized
        || session->client == NULL || session->operation_pack != pack)
        return PSP_GLYPH_COMPONENT_SIZE_NONE;
    const TilefinchUpdateClientSnapshot *client = &session->client_snapshot;
    if (message != NULL) *message = client->message;
    switch (client->phase) {
        case TILEFINCH_UPDATE_CLIENT_CHECKING:
            return PSP_GLYPH_COMPONENT_SIZE_CHECKING;
        case TILEFINCH_UPDATE_CLIENT_AVAILABLE:
            if (bytes != NULL) *bytes = client->manifest.package_size;
            return PSP_GLYPH_COMPONENT_SIZE_READY;
        case TILEFINCH_UPDATE_CLIENT_ERROR:
        case TILEFINCH_UPDATE_CLIENT_UP_TO_DATE:
            return PSP_GLYPH_COMPONENT_SIZE_FAILED;
        default:
            return PSP_GLYPH_COMPONENT_SIZE_NONE;
    }
}

bool psp_glyph_component_session_select_operation(
    PspGlyphComponentSession *session, Budget *budget,
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack)
{
    const TilefinchGlyphPackSpec *spec = tilefinch_glyph_pack_spec(pack);
    if (session == NULL || budget == NULL || paths == NULL
        || !paths->slotted || spec == NULL
        || psp_glyph_component_session_active(session)) return false;
    clear_operation(session);
    session->budget = budget;
    session->select_failure = NULL;
    if (!ensure_root(session)) return false;
    /* Only the name: the candidate folder is emptied and created when the
       download begins, so the offer's size check writes nothing. */
    if (!tilefinch_glyph_component_download_path(
            paths->install_root, pack, session->package_path,
            sizeof(session->package_path))) {
        session->select_failure = "FONT PACK FOLDER COULD NOT BE CREATED";
        return false;
    }
    uint64_t sequence = 0;
    uint8_t digest[32] = {0};
    TilefinchUpdateRoot terminal_root = {0};
    bool installed = tilefinch_glyph_component_resolve_verified(
        budget, paths, pack, &session->root, &sequence, digest,
        &terminal_root, NULL, 0);
    session->client = tilefinch_update_client_create(
        budget, &(TilefinchUpdateClientOptions) {
            .embedded_root = &session->root,
            .trusted_root = installed
                && terminal_root.version > session->root.version
                ? &terminal_root : NULL,
            .installed_sequence = sequence,
            .installed_package_sha256 = digest,
            .installed_sequence_valid = installed,
            .installed_pair_valid = installed,
            .launcher_protocol = TILEFINCH_GLYPH_COMPONENT_ABI,
            .repository_owner = TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER,
            .repository_name = TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME,
            .trust = TILEFINCH_UPDATE_TRUST_SIGNED,
            .package_part_path = session->package_path,
            .metadata_asset = spec->metadata_asset,
            .artifact = TILEFINCH_UPDATE_ARTIFACT_GLYPH_COMPONENT
        });
    session->operation_pack = pack;
    session->operation_initialized = session->client != NULL;
    /* Every option above is fixed and valid: only allocation can refuse. */
    if (!session->operation_initialized)
        session->select_failure = "NOT ENOUGH MEMORY FOR FONT PACK";
    return session->operation_initialized;
}

static void begin_download(PspGlyphComponentSession *session,
                           const TilefinchInstallPaths *paths)
{
    char package_path[TILEFINCH_INSTALL_PATH_LIMIT];
    if (paths == NULL || !tilefinch_glyph_component_prepare_download(
            paths->install_root, session->operation_pack, package_path,
            sizeof(package_path))) {
        /* Ends the attempt, as an installer that cannot start does. */
        session->auto_install = false;
        session->install_refused = true;
        session->download_folder_failed = true;
        return;
    }
    (void) tilefinch_update_client_begin_download(session->client);
}

PspGlyphComponentPrimaryResult psp_glyph_component_session_primary(
    PspGlyphComponentSession *session,
    const TilefinchInstallPaths *paths, TilefinchView *view)
{
    if (session == NULL || !session->operation_initialized
        || session->client == NULL)
        return PSP_GLYPH_COMPONENT_PRIMARY_NONE;
    session->install_refused = false;
    session->download_folder_failed = false;
    session->failure_reported = false;
    if (session->installer != NULL) {
        if (session->install_snapshot.phase
                == TILEFINCH_UPDATE_INSTALL_COMPLETE) {
            finish_activated_install(session, paths);
            return PSP_GLYPH_COMPONENT_PRIMARY_NONE;
        }
        if (session->install_snapshot.phase
                == TILEFINCH_UPDATE_INSTALL_ERROR
            || session->install_snapshot.phase
                == TILEFINCH_UPDATE_INSTALL_CANCELLED) {
            if (tilefinch_glyph_component_install_activated(
                    session->installer)) {
                finish_activated_install(session, paths);
                return PSP_GLYPH_COMPONENT_PRIMARY_NONE;
            }
            tilefinch_glyph_component_install_destroy(session->installer);
            session->installer = NULL;
        } else {
            return PSP_GLYPH_COMPONENT_PRIMARY_NONE;
        }
    }
    memset(&session->install_snapshot, 0, sizeof(session->install_snapshot));
    client_snapshot_refresh(session);
    switch (session->client_snapshot.phase) {
        case TILEFINCH_UPDATE_CLIENT_IDLE:
        case TILEFINCH_UPDATE_CLIENT_ERROR:
        case TILEFINCH_UPDATE_CLIENT_UP_TO_DATE:
            session->auto_install = true;
            return PSP_GLYPH_COMPONENT_PRIMARY_CHECK_REQUIRED;
        case TILEFINCH_UPDATE_CLIENT_AVAILABLE:
            session->auto_install = true;
            begin_download(session, paths);
            break;
        case TILEFINCH_UPDATE_CLIENT_DOWNLOADED: {
            size_t envelope_length = 0;
            const uint8_t *envelope = tilefinch_update_client_envelope(
                session->client, &envelope_length);
            session->installer = tilefinch_glyph_component_install_create(
                session->budget,
                &(TilefinchGlyphComponentInstallOptions) {
                    .envelope = envelope,
                    .envelope_length = envelope_length,
                    .manifest = &session->client_snapshot.manifest,
                    .manifest_digest =
                        session->client_snapshot.manifest_digest,
                    .install_root = paths->install_root,
                    .pack = session->operation_pack
                });
            if (session->installer != NULL) {
                (void) tilefinch_glyph_component_install_snapshot(
                    session->installer, &session->install_snapshot);
                deactivate_runtime(session, view);
            } else {
                /* Ends the attempt: pump_operation() would otherwise retry
                   the allocations and the open on every frame, unreported. */
                session->auto_install = false;
                session->install_refused = true;
            }
            break;
        }
        default:
            break;
    }
    return PSP_GLYPH_COMPONENT_PRIMARY_NONE;
}

bool psp_glyph_component_session_begin_check(
    PspGlyphComponentSession *session, uint64_t now_unix, bool clock_valid)
{
    return session != NULL && session->client != NULL
        && tilefinch_update_client_begin_check(
               session->client, now_unix, clock_valid);
}

bool psp_glyph_component_session_cancel(PspGlyphComponentSession *session)
{
    if (session == NULL) return false;
    return session->installer != NULL
        ? tilefinch_glyph_component_install_cancel(session->installer)
        : tilefinch_update_client_cancel(session->client);
}

bool psp_glyph_component_session_pump_operation(
    PspGlyphComponentSession *session,
    const TilefinchInstallPaths *paths, TilefinchView *view)
{
    if (session == NULL) return false;
    if (session->installer != NULL) {
        bool was_installing = installer_owns_runtime(session);
        (void) tilefinch_glyph_component_install_pump(
            session->installer, GLYPH_COMPONENT_IO_UNIT);
        (void) tilefinch_glyph_component_install_snapshot(
            session->installer, &session->install_snapshot);
        if (session->install_snapshot.phase
                == TILEFINCH_UPDATE_INSTALL_COMPLETE) {
            finish_activated_install(session, paths);
        } else if (session->install_snapshot.phase
                       == TILEFINCH_UPDATE_INSTALL_ERROR
                   && tilefinch_glyph_component_install_activated(
                          session->installer)) {
            finish_activated_install(session, paths);
        } else if (session->install_snapshot.phase
                       == TILEFINCH_UPDATE_INSTALL_ERROR
                   || session->install_snapshot.phase
                       == TILEFINCH_UPDATE_INSTALL_CANCELLED) {
            /* Failed/cancelled staging did not replace the incumbent, but
               it detached all packs too. Restore once after mutation ends,
               retaining only the terminal snapshot for UI and retry. */
            if (was_installing) session->reattach_pending = true;
            session->auto_install = false;
            tilefinch_glyph_component_install_destroy(session->installer);
            session->installer = NULL;
        }
        return true;
    }
    if (session->client == NULL) return false;
    (void) tilefinch_update_client_pump(session->client, 2000u);
    client_snapshot_refresh(session);
    if (session->auto_install
        && session->client_snapshot.phase
               == TILEFINCH_UPDATE_CLIENT_AVAILABLE) {
        begin_download(session, paths);
        client_snapshot_refresh(session);
    } else if (session->auto_install
               && session->client_snapshot.phase
                      == TILEFINCH_UPDATE_CLIENT_DOWNLOADED) {
        (void) psp_glyph_component_session_primary(session, paths, view);
    }
    return true;
}

bool psp_glyph_component_session_active(
    const PspGlyphComponentSession *session)
{
    if (session == NULL) return false;
    if (session->installer != NULL
        && session->install_snapshot.phase
               < TILEFINCH_UPDATE_INSTALL_COMPLETE) return true;
    return session->client != NULL
        && (session->client_snapshot.phase
                == TILEFINCH_UPDATE_CLIENT_CHECKING
            || session->client_snapshot.phase
                == TILEFINCH_UPDATE_CLIENT_DOWNLOADING
            || session->client_snapshot.phase
                == TILEFINCH_UPDATE_CLIENT_CANCELLING);
}

const char *psp_glyph_component_session_select_failure(
    const PspGlyphComponentSession *session)
{
    return session == NULL ? NULL : session->select_failure;
}

static const char *operation_failure(const PspGlyphComponentSession *session)
{
    if (session->operation_initialized
        && (session->installer != NULL
            || session->install_snapshot.phase == TILEFINCH_UPDATE_INSTALL_ERROR
            || session->install_snapshot.phase == TILEFINCH_UPDATE_INSTALL_CANCELLED))
        return session->install_snapshot.phase
                == TILEFINCH_UPDATE_INSTALL_ERROR
            ? session->install_snapshot.message : NULL;
    if (session->download_folder_failed)
        return "FONT PACK FOLDER COULD NOT BE CREATED";
    if (session->install_refused) return "FONT PACK INSTALL COULD NOT START";
    return session->client != NULL
            && session->client_snapshot.phase == TILEFINCH_UPDATE_CLIENT_ERROR
        ? session->client_snapshot.message : NULL;
}

const char *psp_glyph_component_session_take_failure(
    PspGlyphComponentSession *session)
{
    if (session == NULL) return NULL;
    const char *failure = operation_failure(session);
    if (failure == NULL || failure[0] == '\0') {
        session->failure_reported = false;
        return NULL;
    }
    if (session->failure_reported) return NULL;
    session->failure_reported = true;
    return failure;
}

bool psp_glyph_component_session_remove(
    PspGlyphComponentSession *session,
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack,
    TilefinchView *view)
{
    if (session == NULL || !psp_glyph_component_session_installed(
            session, pack) || psp_glyph_component_session_active(session))
        return false;
    if ((session->attached_mask & pack_bit(pack)) != 0) {
        deactivate_runtime(session, view);
        /* Removal detaches every pack, including the interface language.
           Restore survivors after either outcome, not only after success. */
        session->reattach_pending = true;
    }
    bool removed = tilefinch_glyph_component_remove(paths, pack);
    if (removed) clear_operation(session);
    /* A failed write can still have changed the durable markers. */
    psp_glyph_component_session_probe(session, paths);
    return removed;
}

const char *psp_glyph_component_installed_status(TilefinchGlyphPack pack,
                                                 bool relaid)
{
    if (!relaid) return "Installed. Reload the page to redraw it";
    return pack == TILEFINCH_GLYPH_PACK_COLOR_EMOJI
        ? "Installed" : "Language pack installed";
}
