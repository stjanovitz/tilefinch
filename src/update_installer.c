#include "tilefinch/update.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tilefinch/component_store.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/sha256.h"
#include "tilefinch/psp_boot_cache.h"

#define INSTALL_IO_CHUNK (16u * 1024u)
#define INSTALL_REMOVE_ENTRY_LIMIT 256u
/* remove_tree_bounded deletes up to INSTALL_REMOVE_ENTRY_LIMIT entries per
   call, so a larger stale tree shrinks with each round. */
#define INSTALL_REMOVE_ROUNDS 16u
#define INSTALL_REMOVE_DEPTH_LIMIT 8u
#define INSTALL_FREE_SPACE_MARGIN (4u * 1024u * 1024u)

struct TilefinchUpdateInstallJob {
    Budget *budget;
    char package_path[768];
    char install_root[768];
    char data_dir[768];
    char target_path[768];
    char temporary_path[768];
    char old_path[768];
    uint8_t *envelope;
    size_t envelope_length;
    TilefinchUpdateManifest manifest;
    uint8_t manifest_digest[32];
    TilefinchUpdateSlot inactive_slot;
    TilefinchUpdateSlot running_slot;
    TilefinchUpdateTrust trust;
    TilefinchUpdateTarget expected_target;
    bool allow_downgrade;
    TilefinchUpdateState state;
    TilefinchUpdateFaultHook fault;
    void *fault_opaque;
    FILE *package_file;
    FILE *output_file;
    TilefinchSha256 package_sha;
    TilefinchSha256 file_sha;
    uint8_t *buffer;
    uint8_t *table;
    size_t table_bytes;
    TilefinchUpdatePackage package;
    TilefinchUpdateInstallPhase phase;
    TilefinchUpdateStatus status;
    uint64_t bytes_processed;
    uint64_t current_file_bytes;
    size_t file_index;
    bool cancel_requested;
    bool prepare_startup;
    bool startup_begun;
    PspBootCacheCopy startup;
    char startup_source[768], startup_cache[768], startup_temporary[768];
    char message[96];
};

static void install_error(
    TilefinchUpdateInstallJob *job, TilefinchUpdateStatus status,
    const char *message)
{
    if (job->output_file != NULL) {
        fclose(job->output_file);
        job->output_file = NULL;
    }
    job->phase = TILEFINCH_UPDATE_INSTALL_ERROR;
    job->status = status;
    snprintf(job->message, sizeof(job->message), "%s", message);
}

static bool install_fault(
    TilefinchUpdateInstallJob *job, const char *operation)
{
    return job->fault != NULL
        && job->fault(job->fault_opaque, operation);
}

static bool install_sync_file(FILE *file)
{
    if (file == NULL || fflush(file) != 0) return false;
#if defined(__PSP__)
    return true;
#else
    return fsync(fileno(file)) == 0;
#endif
}

/* Flushes the Memory Stick after completed, checked work. Some real
   firmware/storage-driver combinations reject every sync after the checked
   writes and renames succeeded (tilefinch_memory_stick_sync), so each flush
   here is a durability hint and never fails the work before it. None of them
   carries the update's safety: the launcher re-hashes every file of a
   pending slot against the signed table before any trial, and the journal
   commit is an A/B copy (update_journal.c). What a flush buys is that a
   power cut soon after it cannot cost the user a finished download:
   - staged slot: the files are on the card before the promotion rename, so
     a promoted slot does not fail that verification and get discarded;
   - promoted slot: the rename is on the card before the PENDING journal
     names it, for the same reason;
   - startup cache: the receipt reaches the card, so the next boot trusts
     the copy by metadata instead of comparing its bytes. The copy itself is
     flushed before its receipt is written (psp_boot_cache_copy_step, shared
     with the launcher's own copy at boot); where that flush is rejected no
     receipt is written, the copy is kept, and the launcher's byte
     comparison adopts it on the next boot. */
static void install_sync_device(void)
{
    (void) tilefinch_memory_stick_sync();
}

static bool remove_tree_bounded(
    const char *path, unsigned depth, size_t *entries)
{
    if (depth > INSTALL_REMOVE_DEPTH_LIMIT
        || *entries >= INSTALL_REMOVE_ENTRY_LIMIT) return false;
    DIR *directory = opendir(path);
    if (directory == NULL) return errno == ENOENT;
    bool ok = true;
    struct dirent *entry;
    while (ok && (entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0
            || strcmp(entry->d_name, "..") == 0) continue;
        if (++*entries > INSTALL_REMOVE_ENTRY_LIMIT) {
            ok = false;
            break;
        }
        char child[768];
        if (!tilefinch_component_store_join(
                path, entry->d_name, child, sizeof(child))) {
            ok = false;
            break;
        }
        struct stat info;
        if (lstat(child, &info) != 0) {
            ok = false;
        } else if (S_ISDIR(info.st_mode)) {
            ok = remove_tree_bounded(child, depth + 1u, entries);
        } else if (S_ISREG(info.st_mode)) {
            ok = remove(child) == 0;
        } else {
            /* Refuse symlinks and special files rather than following them. */
            ok = false;
        }
    }
    if (closedir(directory) != 0) ok = false;
    return ok && rmdir(path) == 0;
}

/* Removes a stale tree in bounded rounds. True when PATH no longer exists. */
static bool remove_tree_rounds(const char *path)
{
    for (unsigned round = 0; round < INSTALL_REMOVE_ROUNDS; round++) {
        size_t entries = 0;
        if (remove_tree_bounded(path, 0, &entries)) return true;
        /* No progress: a symlink, special file or a refused removal. */
        if (entries == 0) return false;
    }
    return false;
}

static bool install_slot_paths(
    const char *install_root, TilefinchUpdateSlot slot,
    char target[768], char temporary[768], char old[768])
{
    const char *name = slot == TILEFINCH_UPDATE_SLOT_A ? "slot-a"
        : slot == TILEFINCH_UPDATE_SLOT_B ? "slot-b" : NULL;
    if (install_root == NULL || name == NULL
        || !tilefinch_component_store_join(install_root, name, target, 768))
        return false;
    int length = snprintf(temporary, 768, "%s.tmp", target);
    int old_length = snprintf(old, 768, "%s.old", target);
    return length > 0 && (size_t) length < 768
        && old_length > 0 && (size_t) old_length < 768;
}

bool tilefinch_update_install_clear_staging(
    const char *install_root, TilefinchUpdateSlot slot)
{
    char target[768], temporary[768], old[768];
    if (!install_slot_paths(install_root, slot, target, temporary, old))
        return false;
    bool temporary_clear = remove_tree_rounds(temporary);
    return remove_tree_rounds(old) && temporary_clear;
}

/* The journal on the card is the only authority on which slot is active.
   The job captured it when it was created; another writer (the browser's
   trial-health confirmation, the launcher of a different boot) may have
   advanced it since. Every step that deletes or renames a slot tree first
   re-reads it and stops unless it is still exactly the captured state. */
static bool install_journal_unchanged(const TilefinchUpdateInstallJob *job)
{
    TilefinchUpdateState on_disk;
    if (!tilefinch_update_journal_load(job->data_dir, &on_disk, NULL)) {
        /* No readable journal: only the fresh-install default the caller
           derived from the running slot may proceed (update_journal.c then
           writes the first copy). */
        return job->state.generation <= 1u
            && job->state.trial == TILEFINCH_UPDATE_TRIAL_NONE;
    }
    uint8_t expected[TILEFINCH_UPDATE_STATE_BYTES];
    uint8_t actual[TILEFINCH_UPDATE_STATE_BYTES];
    return tilefinch_update_state_encode(&job->state, expected)
               == TILEFINCH_UPDATE_OK
        && tilefinch_update_state_encode(&on_disk, actual)
               == TILEFINCH_UPDATE_OK
        && memcmp(expected, actual, sizeof(expected)) == 0;
}

static bool install_has_free_space(
    const char *path, uint64_t required)
{
    uint64_t available = 0;
    return tilefinch_update_query_free_space(path, &available)
        && available >= required;
}

static bool install_startup_space(void *directory, uint64_t *available)
{
    return tilefinch_update_query_free_space(directory, available);
}

TilefinchUpdateInstallJob *tilefinch_update_install_create(
    Budget *budget, const TilefinchUpdateInstallOptions *options)
{
    if (budget == NULL || options == NULL || options->package_path == NULL
        || options->envelope == NULL || options->envelope_length == 0
        || options->envelope_length > TILEFINCH_UPDATE_MAX_ENVELOPE_BYTES
        || options->manifest == NULL || options->manifest_digest == NULL
        || options->install_root == NULL || options->data_dir == NULL
        || (options->inactive_slot != TILEFINCH_UPDATE_SLOT_A
            && options->inactive_slot != TILEFINCH_UPDATE_SLOT_B)
        || options->inactive_slot == options->current_state.active_slot
        || options->inactive_slot == options->running_slot
        || options->trust > TILEFINCH_UPDATE_TRUST_DEVELOPER_UNSIGNED
        || (options->trust == TILEFINCH_UPDATE_TRUST_SIGNED
            ? (options->expected_target != TILEFINCH_UPDATE_TARGET_STABLE
               && options->expected_target != TILEFINCH_UPDATE_TARGET_BETA)
            : options->expected_target
                  != TILEFINCH_UPDATE_TARGET_DEVELOPER)
        || options->manifest->target != options->expected_target
        || (options->allow_downgrade
            && (options->trust != TILEFINCH_UPDATE_TRUST_SIGNED
                || options->manifest->release_sequence
                       >= options->current_state.installed_sequence))
        || strlen(options->package_path) >= 768
        || strlen(options->install_root) >= 768
        || strlen(options->data_dir) >= 768) return NULL;
    bool have_download_proof = options->download_proof != NULL;
    if (have_download_proof
        && (options->download_proof->table == NULL
            || options->download_proof->table_length < 16u
            || options->download_proof->table_length
                   > TILEFINCH_UPDATE_MAX_PACKAGE_TABLE_BYTES
            || options->download_proof->package_size
                   != options->manifest->package_size
            || memcmp(options->download_proof->package_sha256,
                      options->manifest->package_sha256, 32) != 0))
        return NULL;
    TilefinchUpdateInstallJob *job = budget_calloc_category(
        budget, BUDGET_CATEGORY_SESSION, 1, sizeof(*job));
    if (job == NULL) return NULL;
    job->budget = budget;
    job->buffer = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, INSTALL_IO_CHUNK);
    job->envelope = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, options->envelope_length);
    if (have_download_proof) {
        job->table_bytes = options->download_proof->table_length;
        job->table = budget_malloc_category(
            budget, BUDGET_CATEGORY_SESSION, job->table_bytes);
    }
    if (job->buffer == NULL || job->envelope == NULL
        || (have_download_proof && job->table == NULL)) {
        tilefinch_update_install_destroy(job);
        return NULL;
    }
    memcpy(job->envelope, options->envelope, options->envelope_length);
    job->envelope_length = options->envelope_length;
    job->manifest = *options->manifest;
    memcpy(job->manifest_digest, options->manifest_digest, 32);
    job->inactive_slot = options->inactive_slot;
    job->trust = options->trust;
    job->expected_target = options->expected_target;
    job->allow_downgrade = options->allow_downgrade;
    job->prepare_startup = options->prepare_startup;
    job->state = options->current_state;
    job->running_slot = options->running_slot;
    job->fault = options->fault;
    job->fault_opaque = options->fault_opaque;
    if (have_download_proof) {
        memcpy(job->table, options->download_proof->table, job->table_bytes);
        if (tilefinch_update_parse_package_table(
                job->table, job->table_bytes,
                options->manifest->package_size,
                &job->package) != TILEFINCH_UPDATE_OK) {
            tilefinch_update_install_destroy(job);
            return NULL;
        }
    }
    snprintf(job->package_path, sizeof(job->package_path), "%s",
             options->package_path);
    snprintf(job->install_root, sizeof(job->install_root), "%s",
             options->install_root);
    snprintf(job->data_dir, sizeof(job->data_dir), "%s", options->data_dir);
    if (!install_slot_paths(
            job->install_root, options->inactive_slot, job->target_path,
            job->temporary_path, job->old_path)) {
        tilefinch_update_install_destroy(job);
        return NULL;
    }
    job->package_file = fopen(job->package_path, "rb");
    if (job->package_file == NULL) {
        tilefinch_update_install_destroy(job);
        return NULL;
    }
    if (have_download_proof) {
        struct stat package_info;
        if (stat(job->package_path, &package_info) != 0
            || !S_ISREG(package_info.st_mode)
            || package_info.st_size < 0
            || (uint64_t) package_info.st_size
                   != options->manifest->package_size) {
            tilefinch_update_install_destroy(job);
            return NULL;
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_PREPARING;
        snprintf(job->message, sizeof(job->message), "PREPARING UPDATE...");
    } else {
        tilefinch_sha256_init(&job->package_sha);
        job->phase = TILEFINCH_UPDATE_INSTALL_VERIFYING;
        snprintf(job->message, sizeof(job->message), "VERIFYING DOWNLOAD...");
    }
    return job;
}

void tilefinch_update_install_destroy(TilefinchUpdateInstallJob *job)
{
    if (job == NULL) return;
    psp_boot_cache_copy_close(&job->startup);
    if (job->output_file != NULL) fclose(job->output_file);
    if (job->package_file != NULL) fclose(job->package_file);
    Budget *budget = job->budget;
    budget_free(budget, job->table);
    budget_free(budget, job->envelope);
    budget_free(budget, job->buffer);
    memset(job, 0, sizeof(*job));
    budget_free(budget, job);
}

bool tilefinch_update_install_cancel(TilefinchUpdateInstallJob *job)
{
    if (job == NULL || job->phase >= TILEFINCH_UPDATE_INSTALL_PROMOTING)
        return false;
    job->cancel_requested = true;
    snprintf(job->message, sizeof(job->message), "STOPPING...");
    return true;
}

static bool install_read_table(TilefinchUpdateInstallJob *job)
{
    uint8_t header[16];
    if (fseek(job->package_file, 0, SEEK_SET) != 0
        || fread(header, 1, sizeof(header), job->package_file)
               != sizeof(header)) return false;
    uint32_t table_length = (uint32_t) header[12] << 24
        | (uint32_t) header[13] << 16
        | (uint32_t) header[14] << 8 | header[15];
    if (table_length
        > TILEFINCH_UPDATE_MAX_PACKAGE_TABLE_BYTES - sizeof(header))
        return false;
    job->table_bytes = sizeof(header) + table_length;
    job->table = budget_malloc_category(
        job->budget, BUDGET_CATEGORY_SESSION, job->table_bytes);
    if (job->table == NULL) return false;
    memcpy(job->table, header, sizeof(header));
    if (fread(
            job->table + sizeof(header), 1, table_length,
            job->package_file) != table_length) return false;
    return tilefinch_update_parse_package_table(
               job->table, job->table_bytes, job->manifest.package_size,
               &job->package) == TILEFINCH_UPDATE_OK;
}

static bool install_prepare(TilefinchUpdateInstallJob *job)
{
    uint64_t required =
        job->manifest.package_size
            > UINT64_MAX - INSTALL_FREE_SPACE_MARGIN
        ? UINT64_MAX
        : job->manifest.package_size + INSTALL_FREE_SPACE_MARGIN;
    if (!install_journal_unchanged(job)) {
        job->status = TILEFINCH_UPDATE_INVALID_ARGUMENT;
        return false;
    }
    /* Reclaim any stale temporary or old slot trees before checking free
       space, so an interrupted previous install does not block a retry.
       remove_tree_bounded already treats a missing tree as removed; errno
       after a failure is whatever its last call left, so it is not read. */
    if (install_fault(job, "before-remove-temporary")) return false;
    if (!remove_tree_rounds(job->temporary_path)) return false;
    if (install_fault(job, "before-remove-old")) return false;
    if (!remove_tree_rounds(job->old_path)) return false;
    if (!install_has_free_space(job->install_root, required)) {
        job->status = TILEFINCH_UPDATE_NO_SPACE;
        return false;
    }
    if (install_fault(job, "before-create-temporary")) return false;
    return mkdir(job->temporary_path, 0777) == 0;
}

static bool install_open_entry(TilefinchUpdateInstallJob *job)
{
    const TilefinchUpdatePackageEntry *entry =
        &job->package.entries[job->file_index];
    char output_path[768];
    if (!tilefinch_component_store_join(
            job->temporary_path, entry->path,
            output_path, sizeof(output_path))
        || !tilefinch_component_store_make_parents(output_path)
        || fseek(
               job->package_file, (long) entry->payload_offset,
               SEEK_SET) != 0
        || install_fault(job, "before-open-output")) return false;
    job->output_file = fopen(output_path, "wb");
    if (job->output_file == NULL) return false;
    tilefinch_sha256_init(&job->file_sha);
    job->current_file_bytes = 0;
    return true;
}

static bool install_write_metadata(TilefinchUpdateInstallJob *job)
{
    char path[768];
    if (!tilefinch_component_store_join(
            job->temporary_path, "slot.tfum", path, sizeof(path)))
        return false;
    if (install_fault(job, "before-write-slot-envelope")) return false;
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL
        && fwrite(job->envelope, 1, job->envelope_length, file)
               == job->envelope_length;
    if (ok && install_fault(job, "after-write-slot-envelope")) ok = false;
    if (ok && install_fault(job, "before-sync-slot-envelope")) ok = false;
    ok = ok
        && install_sync_file(file);
    if (ok && install_fault(job, "after-sync-slot-envelope")) ok = false;
    if (file != NULL && fclose(file) != 0) ok = false;
    if (!ok) return false;
    if (!tilefinch_component_store_join(
            job->temporary_path, "slot.tfut", path, sizeof(path)))
        return false;
    if (install_fault(job, "before-write-slot-table")) return false;
    file = fopen(path, "wb");
    ok = file != NULL
        && fwrite(job->table, 1, job->table_bytes, file) == job->table_bytes;
    if (ok && install_fault(job, "after-write-slot-table")) ok = false;
    if (ok && install_fault(job, "before-sync-slot-table")) ok = false;
    ok = ok
        && install_sync_file(file);
    if (ok && install_fault(job, "after-sync-slot-table")) ok = false;
    if (file != NULL && fclose(file) != 0) ok = false;
    if (!ok) return false;
    if (!tilefinch_component_store_join(
            job->temporary_path, "TARGET", path, sizeof(path))
        || install_fault(job, "before-write-target-marker")) {
        return false;
    }
    uint8_t target_marker[33] = {(uint8_t) job->expected_target};
    memcpy(target_marker + 1u, job->manifest_digest, 32);
    file = fopen(path, "wb");
    ok = file != NULL
        && fwrite(target_marker, 1, sizeof(target_marker), file)
               == sizeof(target_marker);
    if (ok && install_fault(job, "after-write-target-marker")) ok = false;
    if (ok && install_fault(job, "before-sync-target-marker")) ok = false;
    ok = ok && install_sync_file(file);
    if (ok && install_fault(job, "after-sync-target-marker")) ok = false;
    if (file != NULL && fclose(file) != 0) ok = false;
    if (!ok) return false;
    if (job->trust == TILEFINCH_UPDATE_TRUST_DEVELOPER_UNSIGNED) {
        if (!tilefinch_component_store_join(
                job->temporary_path, "DEVELOPER", path, sizeof(path))
            || install_fault(job, "before-write-developer-marker")) {
            return false;
        }
        file = fopen(path, "wb");
        ok = file != NULL
            && fwrite(job->manifest_digest, 1, 32, file) == 32;
        if (ok && install_fault(job, "after-write-developer-marker"))
            ok = false;
        if (ok && install_fault(job, "before-sync-developer-marker"))
            ok = false;
        ok = ok && install_sync_file(file);
        if (ok && install_fault(job, "after-sync-developer-marker"))
            ok = false;
        if (file != NULL && fclose(file) != 0) ok = false;
        if (!ok) return false;
    }
    if (!tilefinch_component_store_join(
            job->temporary_path, "READY", path, sizeof(path)))
        return false;
    if (install_fault(job, "before-write-ready")) return false;
    file = fopen(path, "wb");
    ok = file != NULL
        && fwrite(job->manifest_digest, 1, 32, file) == 32;
    if (ok && install_fault(job, "after-write-ready")) ok = false;
    if (ok && install_fault(job, "before-sync-ready")) ok = false;
    ok = ok
        && install_sync_file(file);
    if (ok && install_fault(job, "after-sync-ready")) ok = false;
    if (file != NULL && fclose(file) != 0) ok = false;
    if (!ok || install_fault(job, "before-sync-staged-slot")) return false;
    install_sync_device();
    return !install_fault(job, "after-sync-staged-slot");
}

static bool install_promote(TilefinchUpdateInstallJob *job)
{
    if (!install_journal_unchanged(job)) {
        job->status = TILEFINCH_UPDATE_INVALID_ARGUMENT;
        return false;
    }
    /* The target slot is about to stop holding what the journal says it
       holds. While it is labelled the previous (known-good) build or a
       staged candidate, first commit a record that names neither: a power
       cut at any later step then leaves a journal that never sends safe
       start or a trial into a half-replaced or untrialled slot. */
    if (job->state.previous_slot == job->inactive_slot
        || job->state.pending_slot == job->inactive_slot) {
        TilefinchUpdateState retiring = job->state;
        if (retiring.generation == UINT64_MAX) return false;
        retiring.generation++;
        if (retiring.previous_slot == job->inactive_slot) {
            retiring.previous_slot = TILEFINCH_UPDATE_SLOT_NONE;
            retiring.previous_sequence = 0;
            memset(retiring.previous_sha256, 0, 32);
        }
        if (retiring.pending_slot == job->inactive_slot) {
            retiring.pending_slot = TILEFINCH_UPDATE_SLOT_NONE;
            retiring.trial = TILEFINCH_UPDATE_TRIAL_NONE;
            retiring.candidate_sequence = 0;
            memset(retiring.candidate_sha256, 0, 32);
            retiring.candidate_downgrade = false;
        }
        if (install_fault(job, "before-write-retiring-journal")
            || !tilefinch_update_journal_store(
                   job->data_dir, &retiring, job->fault, job->fault_opaque))
            return false;
        job->state = retiring;
        if (install_fault(job, "after-write-retiring-journal")) return false;
    }
    if (install_fault(job, "before-retire-inactive-slot")) return false;
    bool had_target = tilefinch_component_store_rename(
        job->target_path, job->old_path);
    if (!had_target && errno != ENOENT) return false;
    if (had_target
        && install_fault(job, "after-retire-inactive-slot")) return false;
    if (install_fault(job, "before-promote-staged-slot")) return false;
    if (!tilefinch_component_store_rename(
            job->temporary_path, job->target_path)) {
        if (had_target)
            (void) tilefinch_component_store_rename(
                job->old_path, job->target_path);
        return false;
    }
    if (install_fault(job, "after-promote-staged-slot")) return false;
    if (install_fault(job, "before-sync-promoted-slot")) return false;
    install_sync_device();
    if (install_fault(job, "after-sync-promoted-slot")) return false;
    TilefinchUpdateState pending = job->state;
    if (pending.generation == UINT64_MAX) return false;
    pending.generation++;
    pending.pending_slot = job->inactive_slot;
    pending.trial = TILEFINCH_UPDATE_TRIAL_PENDING;
    pending.candidate_sequence =
        job->trust == TILEFINCH_UPDATE_TRUST_DEVELOPER_UNSIGNED
        ? TILEFINCH_UPDATE_DEVELOPER_SEQUENCE
        : job->manifest.release_sequence;
    pending.candidate_downgrade = job->allow_downgrade;
    memcpy(
        pending.candidate_sha256, job->manifest.package_sha256, 32);
    if (install_fault(job, "before-write-pending-journal")
        || !tilefinch_update_journal_store(
            job->data_dir, &pending, job->fault, job->fault_opaque))
        return false;
    job->state = pending;
    if (install_fault(job, "after-write-pending-journal")) return false;
    (void) remove_tree_rounds(job->old_path);
    return true;
}

bool tilefinch_update_install_pump(
    TilefinchUpdateInstallJob *job, size_t maximum_bytes)
{
    if (job == NULL || job->phase >= TILEFINCH_UPDATE_INSTALL_COMPLETE)
        return false;
    if (job->cancel_requested) {
        if (job->output_file != NULL) {
            fclose(job->output_file);
            job->output_file = NULL;
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_CANCELLED;
        job->status = TILEFINCH_UPDATE_CANCELLED;
        snprintf(job->message, sizeof(job->message), "CANCELLED");
        return true;
    }
    size_t quota = maximum_bytes == 0 || maximum_bytes > INSTALL_IO_CHUNK
        ? INSTALL_IO_CHUNK : maximum_bytes;
    if (job->phase == TILEFINCH_UPDATE_INSTALL_VERIFYING) {
        size_t read = fread(job->buffer, 1, quota, job->package_file);
        if (read != 0) {
            if (!tilefinch_sha256_update(
                    &job->package_sha, job->buffer, read)) {
                install_error(job, TILEFINCH_UPDATE_IO, "HASHING FAILED");
                return true;
            }
            job->bytes_processed += read;
            return true;
        }
        uint8_t digest[32];
        if (ferror(job->package_file)
            || job->bytes_processed != job->manifest.package_size
            || !tilefinch_sha256_final(&job->package_sha, digest)
            || memcmp(digest, job->manifest.package_sha256, 32) != 0) {
            install_error(
                job, TILEFINCH_UPDATE_PACKAGE_MISMATCH,
                "PACKAGE VERIFICATION FAILED");
            return true;
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_READING_TABLE;
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_READING_TABLE) {
        if (!install_read_table(job)) {
            install_error(job, TILEFINCH_UPDATE_PACKAGE_MISMATCH,
                          "PACKAGE TABLE IS INVALID");
            return true;
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_PREPARING;
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_PREPARING) {
        if (!install_prepare(job)) {
            if (job->status == TILEFINCH_UPDATE_INVALID_ARGUMENT) {
                /* A fresh session re-reads the journal; this one may not. */
                install_error(job, TILEFINCH_UPDATE_INVALID_ARGUMENT,
                              "RESTART TO UPDATE");
                return true;
            }
            install_error(
                job,
                job->status == TILEFINCH_UPDATE_NO_SPACE
                    ? TILEFINCH_UPDATE_NO_SPACE : TILEFINCH_UPDATE_IO,
                job->status == TILEFINCH_UPDATE_NO_SPACE
                    ? "NOT ENOUGH FREE SPACE TO INSTALL"
                    : "STAGING DIRECTORY IS NOT CLEAN");
            return true;
        }
        job->bytes_processed = 0;
        job->phase = TILEFINCH_UPDATE_INSTALL_EXTRACTING;
        snprintf(job->message, sizeof(job->message), "INSTALLING...");
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_EXTRACTING) {
        if (job->file_index >= job->package.file_count) {
            job->phase = TILEFINCH_UPDATE_INSTALL_FINALIZING;
        } else {
            const TilefinchUpdatePackageEntry *entry =
                &job->package.entries[job->file_index];
            if (job->output_file == NULL && !install_open_entry(job)) {
                install_error(job, TILEFINCH_UPDATE_IO,
                              "UPDATE FILE COULD NOT BE CREATED");
                return true;
            }
            uint64_t remaining = entry->size - job->current_file_bytes;
            size_t chunk = remaining < quota ? (size_t) remaining : quota;
            if (chunk != 0) {
                size_t read = fread(
                    job->buffer, 1, chunk, job->package_file);
                if (read != chunk
                    || install_fault(job, "before-write-payload")
                    || fwrite(job->buffer, 1, read, job->output_file) != read
                    || install_fault(job, "after-write-payload")
                    || !tilefinch_sha256_update(
                           &job->file_sha, job->buffer, read)) {
                    install_error(job, TILEFINCH_UPDATE_IO,
                                  "UPDATE EXTRACTION FAILED");
                    return true;
                }
                job->current_file_bytes += read;
                job->bytes_processed += read;
                return true;
            }
            uint8_t digest[32];
            bool ok = tilefinch_sha256_final(&job->file_sha, digest)
                && memcmp(digest, entry->sha256, 32) == 0
                && !install_fault(job, "before-sync-payload")
                && install_sync_file(job->output_file);
            if (ok && install_fault(job, "after-sync-payload")) ok = false;
            if (fclose(job->output_file) != 0) ok = false;
            job->output_file = NULL;
            if (!ok) {
                install_error(job, TILEFINCH_UPDATE_PACKAGE_MISMATCH,
                              "AN UPDATE FILE DID NOT VERIFY");
                return true;
            }
            job->file_index++;
            return true;
        }
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_FINALIZING) {
        if (!install_write_metadata(job)) {
            install_error(job, TILEFINCH_UPDATE_IO,
                          "UPDATE METADATA COULD NOT BE SAVED");
            return true;
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_PROMOTING;
        snprintf(job->message, sizeof(job->message), "ACTIVATING UPDATE...");
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_PROMOTING) {
        if (!install_promote(job)) {
            if (job->status == TILEFINCH_UPDATE_INVALID_ARGUMENT)
                install_error(job, TILEFINCH_UPDATE_INVALID_ARGUMENT,
                              "RESTART TO UPDATE");
            else
                install_error(job, TILEFINCH_UPDATE_IO,
                              "UPDATE COULD NOT BE ACTIVATED");
            return true;
        }
        /* No readers remain after durable promotion. Reclaim the download
           before admitting the optional startup copy on a nearly full card. */
        if (job->package_file != NULL) {
            fclose(job->package_file);
            job->package_file = NULL;
        }
        (void)remove(job->package_path);
        job->phase = TILEFINCH_UPDATE_INSTALL_PREPARING_STARTUP;
    }
    if (job->phase == TILEFINCH_UPDATE_INSTALL_PREPARING_STARTUP) {
        /* The signed slot and pending journal are already durable. This cache
           is optional: interruption/refusal keeps the ordinary trial/recovery
           boot, never a half-prepared executable or a failed authentication. */
        if (job->prepare_startup) {
            if (!job->startup_begun) {
                job->startup_begun = true;
                if (tilefinch_component_store_join(
                        job->target_path, "EBOOT.PBP", job->startup_source,
                        sizeof(job->startup_source))
                    && psp_boot_cache_paths(job->data_dir, job->startup_cache,
                                            job->startup_temporary,
                                            sizeof(job->startup_cache))
                    && !install_fault(job, "before-prepare-startup"))
                    (void)psp_boot_cache_copy_begin(&job->startup,
                        job->startup_source, job->startup_cache, job->startup_temporary,
                        install_startup_space, job->data_dir);
                return true;
            }
            if (job->startup.result == PSP_BOOT_CACHE_PENDING) {
                if (install_fault(job, "during-prepare-startup"))
                    psp_boot_cache_copy_close(&job->startup);
                else if (psp_boot_cache_copy_step(&job->startup, job->buffer,
                                                 INSTALL_IO_CHUNK, quota) == PSP_BOOT_CACHE_PENDING)
                    return true;
            }
            if (job->startup.result == PSP_BOOT_CACHE_CREATED)
                install_sync_device();
        }
        job->phase = TILEFINCH_UPDATE_INSTALL_COMPLETE;
        job->status = TILEFINCH_UPDATE_OK;
        snprintf(job->message, sizeof(job->message), "READY TO RESTART");
    }
    return true;
}

bool tilefinch_update_install_snapshot(
    const TilefinchUpdateInstallJob *job,
    TilefinchUpdateInstallSnapshot *snapshot)
{
    if (job == NULL || snapshot == NULL) return false;
    *snapshot = (TilefinchUpdateInstallSnapshot) {
        .phase = job->phase,
        .status = job->status,
        .bytes_processed = job->bytes_processed,
        .bytes_total = job->manifest.package_size,
        .files_completed = job->file_index,
        .files_total = job->package.file_count
    };
    snprintf(snapshot->message, sizeof(snapshot->message), "%s",
             job->message);
    return true;
}
