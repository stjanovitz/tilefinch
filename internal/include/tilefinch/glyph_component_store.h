#ifndef TILEFINCH_GLYPH_COMPONENT_STORE_H
#define TILEFINCH_GLYPH_COMPONENT_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/update.h"

typedef enum {
    TILEFINCH_GLYPH_PACK_JAPANESE = 0,
    TILEFINCH_GLYPH_PACK_CHINESE_SIMPLIFIED,
    TILEFINCH_GLYPH_PACK_CHINESE_TRADITIONAL,
    TILEFINCH_GLYPH_PACK_KOREAN,
    TILEFINCH_GLYPH_PACK_COLOR_EMOJI,
    TILEFINCH_GLYPH_PACK_CYRILLIC,
    TILEFINCH_GLYPH_PACK_LATIN_EXTENDED,
    TILEFINCH_GLYPH_PACK_ARABIC,
    TILEFINCH_GLYPH_PACK_HEBREW,
    TILEFINCH_GLYPH_PACK_DEVANAGARI,
    TILEFINCH_GLYPH_PACK_BENGALI_ASSAMESE,
    TILEFINCH_GLYPH_PACK_COUNT
} TilefinchGlyphPack;

_Static_assert(TILEFINCH_GLYPH_PACK_COUNT <= 16,
               "glyph pack mask must fit in uint16_t");

typedef struct {
    const char *id;
    const char *label;
    const char *metadata_asset;
    const char *pack_asset;
    /* DocumentGlyphScript bits whose page text this pack draws. Lazy
       attachment and the in-page install offer both key off this, so a new
       pack needs only a catalog row. Zero (color emoji) is never hinted. */
    uint16_t page_scripts;
    /* Display-only size for the in-page offer; the signed manifest's size
       governs the download and its free-space preflight. */
    uint16_t approximate_kib;
} TilefinchGlyphPackSpec;

const TilefinchGlyphPackSpec *tilefinch_glyph_pack_spec(
    TilefinchGlyphPack pack);
/* BrowserGlyphLanguage is persisted as an integer in the profile. Keep the
   translation next to the pack catalog so the settings UI and component
   session cannot drift. Embedded/invalid language values have no pack. */
bool tilefinch_glyph_pack_for_language(
    unsigned language, TilefinchGlyphPack *pack);

/* Resolver checks active then the last signed previous generation. A durable
   uninstall marker suppresses both after an interrupted removal. */
bool tilefinch_glyph_component_resolve(
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack,
    char *output, size_t output_size);
bool tilefinch_glyph_component_installed_identity(
    Budget *budget, const TilefinchInstallPaths *paths,
    TilefinchGlyphPack pack, const TilefinchUpdateRoot *root,
    uint64_t *sequence, uint8_t package_sha256[32]);
/* Verifies the signed installed generation and returns its sequence, digest,
   optional terminal rotated root, and the exact verified pack.tfgf path from
   that same directory so verification and loading cannot split across active
   and previous directories. */
bool tilefinch_glyph_component_resolve_verified(
    Budget *budget, const TilefinchInstallPaths *paths,
    TilefinchGlyphPack pack, const TilefinchUpdateRoot *root,
    uint64_t *sequence, uint8_t package_sha256[32],
    TilefinchUpdateRoot *terminal_root,
    char *output, size_t output_size);

typedef struct TilefinchGlyphComponentInstall
    TilefinchGlyphComponentInstall;

typedef enum {
    TILEFINCH_GLYPH_INSTALL_FAULT_SELF_CHECK = 0,
    TILEFINCH_GLYPH_INSTALL_FAULT_REMOVE_PREVIOUS,
    TILEFINCH_GLYPH_INSTALL_FAULT_ACTIVATE_CANDIDATE,
    TILEFINCH_GLYPH_INSTALL_FAULT_TOMBSTONE_UNLINK
} TilefinchGlyphInstallFaultPoint;
typedef bool (*TilefinchGlyphInstallFaultHook)(
    void *opaque, TilefinchGlyphInstallFaultPoint point);

typedef struct {
    const uint8_t *envelope;
    size_t envelope_length;
    const TilefinchUpdateManifest *manifest;
    const uint8_t *manifest_digest;
    const char *install_root;
    TilefinchGlyphPack pack;
    TilefinchGlyphInstallFaultHook fault;
    void *fault_opaque;
} TilefinchGlyphComponentInstallOptions;

/* Names the file the pack's download goes in, touching nothing on the
   card (a size check must not write). */
bool tilefinch_glyph_component_download_path(
    const char *install_root, TilefinchGlyphPack pack,
    char *output, size_t output_size);

/* Empties the pack's candidate directory and names the file its download goes
   in; called when the download begins. The installer takes the verified package from there: a staged package
   only ever moves within one directory, because the PSP's rename cannot be
   relied on to move a file between directories (PPSSPP drops the target's
   directory and renames in place). */
bool tilefinch_glyph_component_prepare_download(
    const char *install_root, TilefinchGlyphPack pack,
    char *output, size_t output_size);

TilefinchGlyphComponentInstall *tilefinch_glyph_component_install_create(
    Budget *budget, const TilefinchGlyphComponentInstallOptions *options);
void tilefinch_glyph_component_install_destroy(
    TilefinchGlyphComponentInstall *job);
bool tilefinch_glyph_component_install_cancel(
    TilefinchGlyphComponentInstall *job);
bool tilefinch_glyph_component_install_pump(
    TilefinchGlyphComponentInstall *job, size_t maximum_bytes);
bool tilefinch_glyph_component_install_snapshot(
    const TilefinchGlyphComponentInstall *job,
    TilefinchUpdateInstallSnapshot *snapshot);
bool tilefinch_glyph_component_install_activated(
    const TilefinchGlyphComponentInstall *job);
bool tilefinch_glyph_component_remove(
    const TilefinchInstallPaths *paths, TilefinchGlyphPack pack);

#endif
