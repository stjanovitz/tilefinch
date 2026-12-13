/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_DEVICE_H
#define TILEFINCH_DEVICE_H
/* Static device target. Unlike a desktop context, the platform supplies
   one fixed-screen view with a staged font pack and native services. */
#include "tilefinch/advanced.h"
#include "tilefinch/preferences.h"
#include "tilefinch/budget.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TilefinchDeviceSetup TilefinchDeviceSetup;
typedef enum {
    TILEFINCH_DEVICE_REALISTIC, TILEFINCH_DEVICE_STRICT, TILEFINCH_DEVICE_LAB
} TilefinchDevicePolicy;
typedef struct {
    TilefinchDevicePolicy policy;
    size_t memory_bytes, heap_bytes, app_heap_bytes;
    size_t scripts, script_bytes, script_file_bytes;
    unsigned long script_timeout_ms;
    const char *cache_directory;
    bool write_cache, reference_audio;
    const char *sans, *serif, *italic, *bold, *serif_bold, *metric, *metric_bold;
} TilefinchDeviceOptions;

typedef enum {
    TILEFINCH_SETUP_OK, TILEFINCH_SETUP_MEMORY, TILEFINCH_SETUP_POLICY, TILEFINCH_SETUP_FONTS
} TilefinchSetupStatus;

/* All strings are copied by prepare. Open consumes the setup even on
   failure. An abandoned setup must be released with discard. */
TilefinchSetupStatus tilefinch_prepare_device(const TilefinchDeviceOptions *options,
                                             TilefinchDeviceSetup **out, size_t *file_limit);
void tilefinch_discard_device(TilefinchDeviceSetup *setup);
TilefinchView *tilefinch_open_device(TilefinchDeviceSetup *setup, char *error, size_t capacity);
/* Native platform allocations participate in the same page ceiling.
   The allocator is valid until view destruction; never reinitialize it. */
Budget *tilefinch_view_allocator(TilefinchView *view);
bool tilefinch_view_seed_replay(TilefinchView *, char *error, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
