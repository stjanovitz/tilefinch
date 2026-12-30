#include "tilefinch/platform.h"
#ifdef TILEFINCH_HOST_VIEWS
#include "host_scope.h"
#endif
#include "store_io.h"
#include "tilefinch/work_ledger.h"
#include "tilefinch_test_faults.h"

#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "storage_space.inc"

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_RESOURCE, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_RESOURCE, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_RESOURCE, (p), (s))

#if defined(__linux__)
#include <sys/random.h>
#endif

#ifndef TILEFINCH_HOST_VIEWS
static TilefinchPlatformServices installed_services;
#else
#define installed_services (tilefinch_host_scope->services)
#endif

#ifndef __PSP__
bool tilefinch_platform_distinct_directories(const char *left, const char *right)
{
    /* stat follows symlinks and resolves relative components. A string
       comparison would allow competing writers through directory aliases. */
    struct stat a, b;
    return left && right && store_stat(left, &a) == 0 && S_ISDIR(a.st_mode)
        && store_stat(right, &b) == 0 && S_ISDIR(b.st_mode)
        && (a.st_dev != b.st_dev || a.st_ino != b.st_ino);
}

#endif

int tilefinch_platform_file_printf(FILE *file, const char *format, ...)
{
    if (file == NULL || format == NULL) return -1;
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t) length >= sizeof(text)) return -1;
    return fwrite(text, 1, (size_t) length, file) == (size_t) length
        ? length : -1;
}

void tilefinch_format_error(char *error, size_t error_size,
                            const char *format, ...)
{
    if (error == NULL || error_size == 0) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error, error_size, format, arguments);
    va_end(arguments);
}
/* Written by the owner thread only; other threads' checkpoints may read it
   (a frontend rejects them before looking at their flags). */
static _Atomic unsigned render_shell_borrows;

void tilefinch_platform_render_shell_borrow_begin(void)
{
    atomic_store_explicit(
        &render_shell_borrows,
        atomic_load_explicit(&render_shell_borrows, memory_order_relaxed) + 1u,
        memory_order_relaxed);
}

void tilefinch_platform_render_shell_borrow_end(void)
{
    unsigned borrows =
        atomic_load_explicit(&render_shell_borrows, memory_order_relaxed);
    if (borrows != 0u)
        atomic_store_explicit(&render_shell_borrows, borrows - 1u,
                              memory_order_relaxed);
}

void tilefinch_platform_apply_host(TilefinchPlatformServices *services,
                                   const TilefinchHostServices *host)
{
    services->context = host->context;
    services->wall_time_ns = host->wall_time_ns;
    services->monotonic_time_ns = host->monotonic_time_ns;
    services->monotonic_time_us = host->monotonic_time_us;
    services->preferred_language = host->preferred_language;
    services->log_message = host->log_message;
    services->page_dialog = host->page_dialog;
    services->confirm_draft_loss = host->confirm_draft_loss;
}

void tilefinch_platform_set_services(const TilefinchPlatformServices *services)
{
    if (services == NULL) memset(&installed_services, 0,
                                 sizeof(installed_services));
    else installed_services = *services;
}

/* Only the two speculative renames may overwrite an existing name.
   Detect collisions on FAT without relying on a firmware-specific errno.
   The other moves in the transaction have a known-vacant destination. */
static int rename_over(const char *from, const char *to)
{
    struct stat status;
#ifndef __PSP__
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->replace_file_rename_io_error) {
        tilefinch_test_faults()->replace_file_rename_io_error = false;
        errno = EIO;
        return -1;
    }
    if (!tilefinch_test_faults()->replace_file_no_replace) {
#endif
        int result = store_rename(from, to);
        if (result != 0 && (errno == EISDIR || errno == ENOTDIR)) errno = EEXIST;
        return result;
#ifdef TILEFINCH_TEST_FAULTS
    }
#endif
#endif
    if (store_stat(to, &status) == 0) {
        errno = EEXIST;
        return -1;
    }
    return errno == ENOENT ? store_rename(from, to) : -1;
}

#ifdef TILEFINCH_TEST_FAULTS
static bool replace_fault(bool *fault)
{
    bool fire = *fault;
    *fault = false;
    return fire;
}

/* Do not return to the caller: its cleanup would erase the crash state. */
static void replace_process_cut(TilefinchReplaceProcessCut cut)
{
    if (tilefinch_test_faults()->replace_file_process_cut == cut)
        _Exit(86); /* Checked by test_storage_restart_journey.py. */
}
#endif

static bool transaction_path(const char *path, char *out, size_t capacity,
                             const char *suffix)
{
    int n = snprintf(out, capacity, "%s%s", path, suffix);
    return n > 0 && (size_t) n < capacity;
}

bool tilefinch_platform_transaction_paths(const char *path, char *temporary,
                                         char *backup, size_t capacity)
{
    return path != NULL && *path && capacity != 0 && temporary != backup
        && (!temporary || transaction_path(path, temporary, capacity, ".tmp"))
        && (!backup || transaction_path(path, backup, capacity, ".bak"));
}

bool tilefinch_platform_clear_transaction(const char *path, bool retained_backup,
                                         char *scratch, size_t capacity)
{
    if (!tilefinch_platform_transaction_paths(path, scratch, NULL, capacity))
        return false;
    bool ok = store_remove(scratch) == 0 || errno == ENOENT;
    if (!transaction_path(path, scratch, capacity, retained_backup ? ".bak" : ".old"))
        return false;
    if (store_remove(scratch) != 0 && errno != ENOENT) ok = false;
    if (store_remove(path) != 0 && errno != ENOENT) ok = false;
    return ok;
}

FILE *tilefinch_platform_open_committed(const char *path)
{
    if (!path || !*path) { errno = EINVAL; return NULL; }
    FILE *file = store_open(path, "rb");
    if (file != NULL || errno != ENOENT) return file;
    char aside[1280];
    if (!transaction_path(path, aside, sizeof(aside), ".old")) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return store_open(aside, "rb");
}

bool tilefinch_platform_replace_file(const char *temporary, const char *path,
                                     const char *backup)
{
    if (!temporary || !*temporary || !path || !*path || !strcmp(temporary, path)
        || (backup && (!*backup || !strcmp(path, backup)
                       || !strcmp(temporary, backup)))) return false;
    char aside[1280];
    const bool keep = backup != NULL;
    if (!keep) {
        /* A single rename is the fast path and needs no rollback. */
        if (rename_over(temporary, path) == 0) return true;
        if (errno != EEXIST) return false;
        if (!transaction_path(path, aside, sizeof(aside), ".old")
            || !strcmp(temporary, aside)) return false;
        backup = aside;
    }
    /* Never rotate a generation on behalf of a missing or non-regular
       staged file. Refuse to move directories out of the way. */
    struct stat status;
    if (store_stat(temporary, &status) != 0 || !S_ISREG(status.st_mode)) return false;
    if (store_stat(path, &status) != 0)
        return errno == ENOENT && store_rename(temporary, path) == 0;
    if (!S_ISREG(status.st_mode)) {
        /* An empty directory squatting on a disposable file name can be
           repaired; never displace a directory that has contents. */
        return !keep && S_ISDIR(status.st_mode) && store_rmdir(path) == 0 &&
               store_rename(temporary, path) == 0;
    }
#ifdef TILEFINCH_TEST_FAULTS
    if (keep) replace_process_cut(TILEFINCH_REPLACE_BEFORE_ROTATION);
#endif
    if (rename_over(path, backup) != 0) {
        /* Only a confirmed target collision permits retiring the older
           backup. In particular, an I/O error is not a collision. */
        if (errno != EEXIST || store_unlink(backup) != 0) return false;
#ifdef TILEFINCH_TEST_FAULTS
        if (keep) replace_process_cut(TILEFINCH_REPLACE_AFTER_RETIRING_BACKUP);
#endif
        if (store_rename(path, backup) != 0) return false;
    }
    bool refuse = false;
#ifdef TILEFINCH_TEST_FAULTS
    if (keep) replace_process_cut(TILEFINCH_REPLACE_AFTER_ROTATION);
    if (keep && replace_fault(&tilefinch_test_faults()->replace_file_crash_after_backup))
        return false;
    refuse = replace_fault(&tilefinch_test_faults()->replace_file_fail_install);
#endif
    if (!refuse && store_rename(temporary, path) == 0) {
#ifdef TILEFINCH_TEST_FAULTS
        if (keep) replace_process_cut(TILEFINCH_REPLACE_AFTER_INSTALL);
#endif
        if (!keep) (void) store_unlink(backup);
        return true;
    }
    (void) store_rename(backup, path);
    return false;
}

bool tilefinch_platform_replace_file_no_copy(const char *temporary,
                                             const char *path)
{
    struct stat status;
    if (!temporary || !*temporary || !path || !*path || !strcmp(temporary, path)
        || store_stat(temporary, &status) != 0 || !S_ISREG(status.st_mode)) return false;
    if (rename_over(temporary, path) == 0) return true;
    if (errno != EEXIST || store_unlink(path) != 0) return false;
#ifdef TILEFINCH_TEST_FAULTS
    if (replace_fault(&tilefinch_test_faults()->replace_file_fail_install))
        return false;
#endif
    return store_rename(temporary, path) == 0;
}

bool tilefinch_platform_finish_file(FILE *file, bool complete,
                                   const char *temporary, const char *path,
                                   const char *backup)
{
    if (file == NULL) return false;
    if (ferror(file)) complete = false;
    if (fclose(file) == 0 && complete &&
        tilefinch_platform_replace_file(temporary, path, backup)) return true;
    (void) store_unlink(temporary);
    return false;
}

uint64_t tilefinch_platform_wall_time_ns(void)
{
    if (installed_services.wall_time_ns != NULL) {
        return installed_services.wall_time_ns(installed_services.context);
    }
#if defined(TIME_UTC)
    struct timespec value;
    if (timespec_get(&value, TIME_UTC) == TIME_UTC) {
        return (uint64_t) value.tv_sec * UINT64_C(1000000000)
               + (uint64_t) value.tv_nsec;
    }
#endif
    time_t seconds = time(NULL);
    return seconds < 0 ? 0
        : (uint64_t) seconds * UINT64_C(1000000000);
}

uint64_t tilefinch_platform_monotonic_time_ns(void)
{
    if (installed_services.monotonic_time_ns != NULL) {
        return installed_services.monotonic_time_ns(
            installed_services.context);
    }
#if defined(CLOCK_MONOTONIC)
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) == 0) {
        return (uint64_t) value.tv_sec * UINT64_C(1000000000)
               + (uint64_t) value.tv_nsec;
    }
#endif
    clock_t ticks = clock();
    if (ticks == (clock_t) -1 || CLOCKS_PER_SEC <= 0)
        return tilefinch_platform_wall_time_ns();
    return (uint64_t) ticks * UINT64_C(1000000000)
           / (uint64_t) CLOCKS_PER_SEC;
}

uint64_t tilefinch_platform_monotonic_time_us(void)
{
    if (installed_services.monotonic_time_us != NULL) {
        return installed_services.monotonic_time_us(
            installed_services.context);
    }
    return tilefinch_platform_monotonic_time_ns() / UINT64_C(1000);
}

const char *tilefinch_platform_preferred_language(void)
{
    if (installed_services.preferred_language != NULL) {
        const char *language = installed_services.preferred_language(
            installed_services.context);
        if (language != NULL && language[0] != '\0') return language;
    }
    return "en";
}

TilefinchDateFormat tilefinch_platform_preferred_date_format(void)
{
    if (installed_services.preferred_date_format != NULL) {
        TilefinchDateFormat format =
            installed_services.preferred_date_format(
                installed_services.context);
        if (format >= TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY
            && format <= TILEFINCH_DATE_FORMAT_DAY_MONTH_YEAR) {
            return format;
        }
    }
    return TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY;
}

bool tilefinch_platform_secure_random(void *data, size_t length)
{
    if (data == NULL && length != 0) return false;
    if (installed_services.secure_random != NULL) {
        return installed_services.secure_random(installed_services.context,
                                                data, length);
    }
#if defined(__APPLE__)
    arc4random_buf(data, length);
    return true;
#elif defined(__linux__)
    size_t offset = 0;
    while (offset < length) {
        ssize_t received = getrandom((unsigned char *) data + offset,
                                     length - offset, 0);
        if (received < 0 && errno == EINTR) continue;
        if (received <= 0) return false;
        offset += (size_t) received;
    }
    return true;
#else
    (void) data;
    (void) length;
    return false;
#endif
}

bool tilefinch_platform_read_asset(Budget *budget, const char *path,
                                size_t maximum_bytes, unsigned char **data,
                                size_t *length)
{
    if (budget == NULL || path == NULL || data == NULL || length == NULL
        || maximum_bytes == 0) return false;
    *data = NULL;
    *length = 0;
    if (installed_services.read_asset != NULL) {
        return installed_services.read_asset(
            installed_services.context, budget, path, maximum_bytes,
            data, length);
    }
    FILE *file = store_open(path, "rb");
    if (file == NULL) return false;
#ifdef __PSP__
    /* Full-file read straight into the caller buffer: disable newlib's 1 KiB
       stdio buffer so Memory Stick transfers run as one contiguous sceIoRead. */
    (void) setvbuf(file, NULL, _IONBF, 0);
#endif
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return false; }
    long end = ftell(file);
    if (end <= 0 || (size_t) end > maximum_bytes
        || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    unsigned char *contents = budget_malloc(budget, (size_t) end);
    if (contents == NULL) { fclose(file); return false; }
    size_t received = fread(contents, 1, (size_t) end, file);
    bool ok = received == (size_t) end && ferror(file) == 0;
    fclose(file);
    if (!ok) {
        budget_free(budget, contents);
        return false;
    }
    *data = contents;
    *length = received;
    return true;
}

bool tilefinch_platform_poll_input(TilefinchPlatformInput *input)
{
    if (input == NULL || installed_services.poll_input == NULL) return false;
    return installed_services.poll_input(installed_services.context, input);
}

bool tilefinch_platform_present_rgb565(const uint16_t *pixels, size_t width,
                                    size_t height, size_t stride_pixels)
{
    if (pixels == NULL || width == 0 || height == 0
        || stride_pixels < width
        || installed_services.present_rgb565 == NULL) return false;
    return installed_services.present_rgb565(
        installed_services.context, pixels, width, height, stride_pixels);
}

void tilefinch_platform_copy_pixel_rows(
    unsigned char *destination, size_t destination_stride,
    const unsigned char *source, size_t source_stride,
    size_t row_bytes, size_t rows)
{
    if (rows == 0 || row_bytes == 0) return;
    if (installed_services.copy_pixel_rows != NULL
        && installed_services.copy_pixel_rows(installed_services.context,
               destination, destination_stride, source, source_stride,
               row_bytes, rows)) return;
    if (destination_stride == row_bytes && source_stride == row_bytes) {
        memcpy(destination, source, row_bytes * rows);
        return;
    }
    for (size_t y = 0; y < rows; y++)
        memcpy(destination + y * destination_stride,
               source + y * source_stride, row_bytes);
}

void tilefinch_platform_retire_frame(const uint16_t *pixels)
{
    if (pixels == NULL || installed_services.retire_frame == NULL) return;
    installed_services.retire_frame(installed_services.context, pixels);
}

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Stall attribution for validation logs: the steps named since the last
   checkpoint, reported when the gap to the next one is visible. Engine
   thread only, like the checkpoints themselves. */
#define STALL_STEP_LIMIT 12u
static struct {
    const char *label;
    uint64_t at_us;
} stall_steps[STALL_STEP_LIMIT];
static size_t stall_step_count;
static uint64_t stall_window_started_us;

static void stall_steps_report(const char *phase, uint64_t now_us)
{
    uint64_t gap = now_us - stall_window_started_us;
    if (stall_window_started_us == 0 || stall_step_count == 0
        || gap < UINT64_C(100000)) return;
    char message[512];
    int used = snprintf(message, sizeof(message),
                        "tilefinch-stall-steps: gap=%lluus to=%s",
                        (unsigned long long) gap, phase);
    for (size_t i = 0; i < stall_step_count && used > 0
                       && (size_t) used < sizeof(message); i++) {
        uint64_t end = i + 1 < stall_step_count
            ? stall_steps[i + 1].at_us : now_us;
        int added = snprintf(message + used, sizeof(message) - (size_t) used,
                             " %s=%llums", stall_steps[i].label,
                             (unsigned long long)
                                 ((end - stall_steps[i].at_us) / 1000u));
        if (added < 0) break;
        if ((size_t) added >= sizeof(message) - (size_t) used) {
            used = (int) sizeof(message) - 1;
            break;
        }
        used += added;
    }
    tilefinch_platform_log_message(message);
}
#endif

void tilefinch_platform_trace_step(const char *label)
{
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (label == NULL || stall_step_count == STALL_STEP_LIMIT) return;
    stall_steps[stall_step_count].label = label;
    stall_steps[stall_step_count].at_us =
        tilefinch_platform_monotonic_time_us();
    stall_step_count++;
#else
    (void) label;
#endif
}

bool tilefinch_platform_cooperate(const char *phase,
                               size_t completed_work_units)
{
    return tilefinch_platform_cooperate_at(phase, completed_work_units, 0u);
}

#ifdef TILEFINCH_VALIDATION_CONTROLS
bool tilefinch_input_reference;
#endif

bool tilefinch_platform_cooperate_at(const char *phase,
                                     size_t completed_work_units,
                                     unsigned boundary)
{
    if (phase == NULL) phase = "engine";
    if (atomic_load_explicit(&render_shell_borrows, memory_order_relaxed) != 0u)
        boundary |= TILEFINCH_COOPERATE_RENDER_SHELL_BORROWED;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    stall_steps_report(phase, tilefinch_platform_monotonic_time_us());
    stall_step_count = 0;
#endif
    /* A checkpoint's own work (cooperative presentation, input polls) is
       the browser's, whatever script or layout it interrupts. */
    unsigned ledger = work_ledger_enter(WORK_LEDGER_OTHER);
    bool result = installed_services.cooperate_at != NULL
        ? installed_services.cooperate_at(
              installed_services.context, phase, completed_work_units,
              boundary)
        : installed_services.cooperate == NULL
        || installed_services.cooperate(
               installed_services.context, phase, completed_work_units);
    work_ledger_leave(ledger);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    stall_window_started_us = tilefinch_platform_monotonic_time_us();
#endif
    return result;
}

bool tilefinch_platform_page_dialog(const TilefinchPageDialogRequest *request,
                                    TilefinchPageDialogResponse *response)
{
    if (request == NULL || response == NULL
        || installed_services.page_dialog == NULL) return false;
    return installed_services.page_dialog(installed_services.context,
                                          request, response);
}

bool tilefinch_platform_media_capture_available(void)
{
    return installed_services.media_capture_start != NULL
        && (installed_services.media_capture_available == NULL
            || installed_services.media_capture_available(
                   installed_services.context));
}

bool tilefinch_platform_confirm_draft_loss(void)
{
    return installed_services.confirm_draft_loss != NULL
        && installed_services.confirm_draft_loss(installed_services.context);
}

MediaCapturePermission tilefinch_platform_media_capture_permission(
    const char *origin, bool *can_remember)
{
    if (can_remember != NULL) *can_remember = false;
    if (origin == NULL || installed_services.media_capture_permission == NULL)
        return MEDIA_CAPTURE_PERMISSION_PROMPT;
    MediaCapturePermission permission =
        installed_services.media_capture_permission(
            installed_services.context, origin, can_remember);
    return permission == MEDIA_CAPTURE_PERMISSION_GRANTED
        || permission == MEDIA_CAPTURE_PERMISSION_DENIED
        ? permission : MEDIA_CAPTURE_PERMISSION_PROMPT;
}

bool tilefinch_platform_media_capture_prompt(
    const TilefinchMediaCapturePrompt *request,
    MediaCapturePromptAnswer *answer)
{
    if (answer != NULL) *answer = MEDIA_CAPTURE_PROMPT_DISMISSED;
    if (request == NULL || answer == NULL
        || installed_services.media_capture_prompt == NULL) return false;
    bool shown = installed_services.media_capture_prompt(
        installed_services.context, request, answer);
    if (!shown || (unsigned) *answer > (unsigned) MEDIA_CAPTURE_PROMPT_BLOCK
        || (*answer == MEDIA_CAPTURE_PROMPT_ALLOW_ALWAYS
            && !request->can_remember))
        *answer = MEDIA_CAPTURE_PROMPT_DISMISSED;
    return shown;
}

bool tilefinch_platform_media_capture_remember(
    const char *origin, MediaCapturePermission permission)
{
    return origin != NULL
        && installed_services.media_capture_remember != NULL
        && installed_services.media_capture_remember(
               installed_services.context, origin, permission);
}

MediaCaptureVerdict tilefinch_platform_media_capture_start(
    MediaCaptureFormat *format)
{
    if (!tilefinch_platform_media_capture_available())
        return MEDIA_CAPTURE_NO_DEVICE;
    MediaCaptureVerdict verdict = installed_services.media_capture_start(
        installed_services.context, format);
    return verdict == MEDIA_CAPTURE_GRANTED || verdict == MEDIA_CAPTURE_BUSY
        || verdict == MEDIA_CAPTURE_NO_DEVICE
        ? verdict : MEDIA_CAPTURE_FAILED;
}

void tilefinch_platform_media_capture_stop(void)
{
    if (installed_services.media_capture_stop != NULL)
        installed_services.media_capture_stop(installed_services.context);
}

uint32_t tilefinch_platform_media_capture_read_since(float *output,
                                                    uint32_t count,
                                                    uint32_t *cursor)
{
    if (output == NULL || cursor == NULL
        || installed_services.media_capture_read_since == NULL) return 0;
    return installed_services.media_capture_read_since(
        installed_services.context, output, count, cursor);
}

bool tilefinch_platform_media_capture_failed(void)
{
    return installed_services.media_capture_failed != NULL
        && installed_services.media_capture_failed(installed_services.context);
}

bool tilefinch_platform_media_capture_input_free(void)
{
    return installed_services.media_capture_input_free == NULL
        || installed_services.media_capture_input_free(
               installed_services.context);
}

bool tilefinch_platform_audio_output_private(void)
{
    return installed_services.audio_output_private != NULL
        && installed_services.audio_output_private(installed_services.context);
}

void tilefinch_platform_log_message(const char *message)
{
    if (message == NULL) return;
    if (installed_services.log_message != NULL) {
        installed_services.log_message(installed_services.context, message);
    } else {
        fputs(message, stderr);
        fputc('\n', stderr);
    }
}

bool tilefinch_platform_query_free_space_with(
    const char *directory, uint64_t *available,
    TilefinchSpaceQuery query, void *opaque)
{
    return tilefinch_storage_query_free_space_impl(
        directory, available, query, opaque);
}

bool tilefinch_platform_query_free_space(
    const char *directory, uint64_t *available)
{
#ifdef TILEFINCH_LIBRARY
    TilefinchHostScope *owner = tilefinch_host_scope;
    if (owner->storage_budget)
        return directory && available && owner->storage.free_space &&
               owner->storage.free_space(owner->user, directory, available);
#endif
    return tilefinch_storage_query_free_space_impl(
        directory, available, tilefinch_storage_system_space_query, NULL);
}
