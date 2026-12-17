#include <pspctrl.h>
#include <pspkernel.h>
#include <psploadexec.h>
#include <psppower.h>

#include "psp_systemctrl_stubs.h"

/*
 * Chrome design tokens. src/psp_ui_theme.h is the source of truth for every
 * colour on this surface; it is macro-only (stdint plus #defines), so the
 * frozen launcher can share it directly instead of carrying its own copy of
 * the hex. The accent is user-selectable in the browser, but the launcher
 * runs before any profile has been read, so it always draws the default.
 */
#include "psp_ui_theme.h"
#include "psp_boot_mark.h"
#include "psp_boot_module.h"
#include "psp_thread_contract.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <stdatomic.h>

#include "tilefinch/build_version.h"
#include "tilefinch/psp_boot_cache.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/psp_display.h"
#include "tilefinch/psp_entropy.h"
#include "tilefinch/psp_threads.h"
#include "tilefinch/update.h"
#include "psp_startup_bundle.h"

PSP_MODULE_INFO("Tilefinch Launcher", 0, 0, 1);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(2048);

#define LAUNCHER_WIDTH PSP_DISPLAY_SCREEN_WIDTH
#define LAUNCHER_HEIGHT PSP_DISPLAY_SCREEN_HEIGHT
#define LAUNCHER_STRIDE PSP_DISPLAY_STRIDE

/* Safe start is a pre-held chord, not a reaction-time prompt. Several fresh
   controller samples cover pad initialization without adding half a second
   to every ordinary launch. Filesystem work runs inside the same window. */
#define LAUNCHER_SAFE_START_WINDOW_US UINT64_C(80000)
#define LAUNCHER_SAFE_START_MAXIMUM_US UINT64_C(160000)
#define LAUNCHER_SAFE_START_POLL_US 16000u

static PspDisplay launcher_display;
static uint16_t *launcher_pixels;
static int launcher_text_x;
static int launcher_text_y;
static bool launcher_frame_visible;
static bool launcher_frame_prepared;
static int launcher_callback_thread_id = -1;
static atomic_int launcher_callback_id = ATOMIC_VAR_INIT(-1);
static atomic_int launcher_callback_status = ATOMIC_VAR_INIT(-1);
/* Startup-only scratch, returned with the launcher before browser libc
   initialization. Large sequential I/O avoids thousands of FAT operations. */
static uint8_t launcher_boot_scratch[128u * 1024u];

#ifdef TILEFINCH_PSP_LAUNCHER_TIMING
#include "psp_boot_timing.h"
static uint64_t launcher_process_entered_us;
typedef struct {
    uint64_t entered_us;
    uint64_t previous_us;
} LauncherTiming;

static void launcher_timing_mark(LauncherTiming *timing, const char *stage)
{
    if (timing == NULL || stage == NULL) return;
    uint64_t now_us = (uint64_t) sceKernelGetSystemTimeWide();
    printf("tilefinch-launcher-timing: stage=%s elapsed=%lluus "
           "delta=%lluus\n",
           stage, (unsigned long long) (now_us - timing->entered_us),
           (unsigned long long) (now_us - timing->previous_us));
    timing->previous_us = now_us;
}
#define LAUNCHER_TIMING_MARK(stage_name) \
    launcher_timing_mark(&launcher_timing, (stage_name))
#else
#define LAUNCHER_TIMING_MARK(stage_name) \
    do { (void) (stage_name); } while (0)
#endif

static const uint8_t *launcher_glyph(char character)
{
    static const uint8_t blank[7] = {0};
    static const uint8_t unknown[7] = {31,17,2,4,4,0,4};
    static const uint8_t letters[26][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14}, {7,2,2,2,2,18,12},
        {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
        {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
    };
    static const uint8_t digits[10][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    static const uint8_t colon[7] = {0,6,6,0,6,6,0};
    static const uint8_t dash[7] = {0,0,0,31,0,0,0};
    static const uint8_t period[7] = {0,0,0,0,0,6,6};
    unsigned char value = (unsigned char) character;
    if (value >= 'a' && value <= 'z') value -= 'a' - 'A';
    if (value >= 'A' && value <= 'Z') return letters[value - 'A'];
    if (value >= '0' && value <= '9') return digits[value - '0'];
    if (value == ' ') return blank;
    if (value == ':') return colon;
    if (value == '-') return dash;
    if (value == '.') return period;
    return unknown;
}

static bool launcher_prepare_frame(void)
{
    if (launcher_frame_prepared) return launcher_pixels != NULL;
    uint16_t *back = psp_display_back_buffer(&launcher_display);
    if (back == NULL) return false;
    if (launcher_frame_visible) {
        uint16_t *front = psp_display_front_buffer(&launcher_display);
        if (front == NULL) return false;
        memcpy(
            back, front,
            PSP_DISPLAY_BUFFER_PIXELS * sizeof(*back));
    }
    launcher_pixels = back;
    launcher_frame_prepared = true;
    return true;
}

static void launcher_clear(void)
{
    if (!launcher_prepare_frame()) return;
    for (int y = 0; y < LAUNCHER_HEIGHT; y++) {
        uint16_t *row = launcher_pixels + (size_t) y * LAUNCHER_STRIDE;
        for (int x = 0; x < LAUNCHER_STRIDE; x++) row[x] = PSP_THEME_GROUND;
    }
    launcher_text_x = 20;
    launcher_text_y = 18;
}

static void launcher_draw_character(
    int x, int y, char character, uint16_t ink, int scale)
{
    const uint8_t *rows = launcher_glyph(character);
    for (int row = 0; row < 7; row++) {
        for (int column = 0; column < 5; column++) {
            if ((rows[row] & (1u << (4 - column))) == 0) continue;
            for (int dy = 0; dy < scale; dy++) {
                uint16_t *destination = launcher_pixels
                    + (size_t) (y + row * scale + dy) * LAUNCHER_STRIDE
                    + x + column * scale;
                for (int dx = 0; dx < scale; dx++) destination[dx] = ink;
            }
        }
    }
}

static void launcher_splash_rect(
    int x, int y, int width, int height, uint16_t color)
{
    /* Splash geometry is compile-time bounded inside 480x272. Keeping this
       private helper branch-free preserves the frozen launcher's size
       headroom; recovery text still uses the checked path above. */
    for (int row = y; row < y + height; row++) {
        uint16_t *destination =
            launcher_pixels + (size_t) row * LAUNCHER_STRIDE;
        for (int column = x; column < x + width; column++)
            destination[column] = color;
    }
}

/* Same corner test the browser's fill_round_rect uses, so the launcher's
   mark lands on exactly the silhouette the boot entrance draws. */
static void launcher_splash_round_rect(
    int x, int y, int width, int height, int radius, uint16_t color)
{
    for (int row = 0; row < height; row++) {
        int dy = 0;
        if (row < radius) dy = radius - row - 1;
        else if (row >= height - radius) dy = radius - (height - row);
        int inset = 0;
        while (inset < radius) {
            int dx = radius - inset - 1;
            if (dx * dx + dy * dy <= radius * radius) break;
            inset++;
        }
        uint16_t *destination =
            launcher_pixels + (size_t) (y + row) * LAUNCHER_STRIDE;
        for (int column = x + inset; column < x + width - inset; column++)
            destination[column] = color;
    }
}

static int launcher_splash_edge(
    int ax, int ay, int bx, int by, int x, int y)
{
    return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
}

static void launcher_splash_triangle(
    int ax, int ay, int bx, int by, int cx, int cy, uint16_t color)
{
    int left = ax < bx ? ax : bx;
    if (cx < left) left = cx;
    int right = ax > bx ? ax : bx;
    if (cx > right) right = cx;
    int top = ay < by ? ay : by;
    if (cy < top) top = cy;
    int bottom = ay > by ? ay : by;
    if (cy > bottom) bottom = cy;
    for (int y = top; y <= bottom; y++) {
        uint16_t *destination =
            launcher_pixels + (size_t) y * LAUNCHER_STRIDE;
        for (int x = left; x <= right; x++) {
            int first = launcher_splash_edge(ax, ay, bx, by, x, y);
            int second = launcher_splash_edge(bx, by, cx, cy, x, y);
            int third = launcher_splash_edge(cx, cy, ax, ay, x, y);
            if ((first < 0 || second < 0 || third < 0)
                && (first > 0 || second > 0 || third > 0)) continue;
            destination[x] = color;
        }
    }
}

static void launcher_draw_text_at(
    int x, int y, const char *text, uint16_t ink, int scale)
{
    if (text == NULL || !launcher_prepare_frame()) return;
    for (; *text != '\0'; text++) {
        if (x + 5 * scale >= LAUNCHER_WIDTH) break;
        launcher_draw_character(x, y, *text, ink, scale);
        x += 6 * scale;
    }
}

static void launcher_publish_prepared(void)
{
    if (!launcher_frame_prepared) return;
    bool accepted = psp_display_publish(&launcher_display);
    if (accepted) launcher_frame_visible = true;
    launcher_frame_prepared = false;
    launcher_pixels = NULL;
}

static void launcher_puts(const char *text)
{
    if (text == NULL || !launcher_prepare_frame()) return;
    for (; *text != '\0'; text++) {
        if (*text == '\n') {
            launcher_text_x = 20;
            launcher_text_y += 18;
            continue;
        }
        if (launcher_text_x + 10 >= LAUNCHER_WIDTH) {
            launcher_text_x = 20;
            launcher_text_y += 18;
        }
        if (launcher_text_y + 14 < LAUNCHER_HEIGHT)
            launcher_draw_character(
                launcher_text_x, launcher_text_y, *text, PSP_THEME_TEXT, 2);
        launcher_text_x += 12;
    }
    launcher_publish_prepared();
}

/*
 * The mark uses the canonical primitive lists in psp_boot_mark.h and the same
 * screen position as the browser's boot entrance, so the LoadExec handoff is
 * a straight cut rather than a change of scene.
 */
#define LAUNCHER_MARK_SIZE TILEFINCH_BOOT_MARK_UNITS
#define LAUNCHER_MARK_LEFT ((LAUNCHER_WIDTH - LAUNCHER_MARK_SIZE) / 2)
#define LAUNCHER_MARK_TOP TILEFINCH_BOOT_MARK_TOP
#define LAUNCHER_MX(value) (LAUNCHER_MARK_LEFT + (value))
#define LAUNCHER_MY(value) (LAUNCHER_MARK_TOP + (value))

static void launcher_present_splash(void)
{
    launcher_clear();
    /* The mark's primitives are compile-time bounded but not NULL-checked, so
       they must not run when the display service refused a frame and
       launcher_clear left no buffer behind. main() already tolerates a failed
       screen init and boots on regardless. */
    if (launcher_pixels == NULL) return;
    uint16_t accent = PSP_THEME_ACCENT_MIDNIGHT;
    uint16_t body = PSP_THEME_ON_ACCENT;
    uint16_t eye = PSP_THEME_TEXT;
#define LAUNCHER_DRAW_MARK_ROUND(x, y, width, height, radius, color) \
    launcher_splash_round_rect(                                  \
        LAUNCHER_MX(x), LAUNCHER_MY(y), width, height, radius, color);
    TILEFINCH_BOOT_MARK_ROUND_RECTS(LAUNCHER_DRAW_MARK_ROUND)
#undef LAUNCHER_DRAW_MARK_ROUND
#define LAUNCHER_DRAW_MARK_TRIANGLE(ax, ay, bx, by, cx, cy, color) \
    launcher_splash_triangle(                                    \
        LAUNCHER_MX(ax), LAUNCHER_MY(ay),                         \
        LAUNCHER_MX(bx), LAUNCHER_MY(by),                         \
        LAUNCHER_MX(cx), LAUNCHER_MY(cy), color);
    TILEFINCH_BOOT_MARK_TRIANGLES(LAUNCHER_DRAW_MARK_TRIANGLE)
#undef LAUNCHER_DRAW_MARK_TRIANGLE
#define LAUNCHER_DRAW_MARK_RECT(x, y, width, height, color) \
    launcher_splash_rect(                                  \
        LAUNCHER_MX(x), LAUNCHER_MY(y), width, height, color);
    TILEFINCH_BOOT_MARK_RECTS(LAUNCHER_DRAW_MARK_RECT)
#undef LAUNCHER_DRAW_MARK_RECT
    /* The hold-L window is live here and only here -- the browser's own
       entrance deliberately carries no controls, because by then the window
       has closed. One muted line, on the launcher's embedded glyphs: the
       launcher must stay independent of the browser's fonts. */
    launcher_draw_text_at(
        177, 248, "HOLD L WHILE STARTING", PSP_THEME_TEXT_MUTED, 1);
    launcher_text_x = 20;
    launcher_text_y = 18;
    launcher_publish_prepared();
}

static bool launcher_screen_init(void)
{
    if (!psp_display_begin(
            &launcher_display, psp_display_system_backend())) {
        return false;
    }
    launcher_clear();
    return launcher_frame_prepared;
}

static int launcher_exit_callback(int arg1, int arg2, void *common)
{
    (void) arg1;
    (void) arg2;
    (void) common;
    sceKernelExitGame();
    return 0;
}

static int launcher_callback_thread(SceSize args, void *argp)
{
    (void) args;
    (void) argp;
    int callback = sceKernelCreateCallback(
        "tilefinch-launcher-exit", launcher_exit_callback, NULL);
    if (callback < 0) return callback;
    int registered = sceKernelRegisterExitCallback(callback);
    atomic_store(&launcher_callback_id, callback);
    atomic_store(&launcher_callback_status, registered);
    if (registered < 0) return registered;
    sceKernelSleepThreadCB();
    /* The owner joins this UID before deleting it. Do not depend on the
       firmware's return-from-thread trampoline to preserve a dormant UID. */
    sceKernelExitThread(0);
    return 0;
}

static void launcher_setup_callbacks(void)
{
    int thread = sceKernelCreateThread(
        "tilefinch-launcher-callback", launcher_callback_thread,
        TILEFINCH_PSP_THREAD_PRIORITY_CALLBACK, 4096, 0, NULL);
    launcher_callback_thread_id = thread;
    if (thread >= 0) (void) sceKernelStartThread(thread, 0, NULL);
}

static bool launcher_retire_callbacks(void *context)
{
    (void) context;
    int callback = atomic_load(&launcher_callback_id);
    if (launcher_callback_thread_id < 0 || callback < 0
        || atomic_load(&launcher_callback_status) < 0) return false;
    /* Firmware retires a thread's callbacks on exit. Delete this owned
       callback while its thread is parked, then wake and join that thread. */
    return sceKernelDeleteCallback(callback) >= 0
        && sceKernelWakeupThread(launcher_callback_thread_id) >= 0
        && psp_thread_wait_end_bounded(launcher_callback_thread_id, 1000000u) >= 0
        && sceKernelDeleteThread(launcher_callback_thread_id) >= 0;
}

static bool launcher_cache_space(void *context, uint64_t *available)
{
    return tilefinch_update_query_free_space(context, available);
}

static bool launcher_slot_path(
    const TilefinchInstallPaths *paths, TilefinchUpdateSlot slot,
    char *output, size_t output_size)
{
    const char *name = slot == TILEFINCH_UPDATE_SLOT_A
        ? "slot-a" : slot == TILEFINCH_UPDATE_SLOT_B ? "slot-b" : NULL;
    if (paths == NULL || name == NULL) return false;
    size_t root_length = strlen(paths->install_root);
    size_t name_length = strlen(name);
    if (root_length + 1u + name_length >= output_size) return false;
    memcpy(output, paths->install_root, root_length);
    output[root_length] = '/';
    memcpy(output + root_length + 1u, name, name_length + 1u);
    return true;
}

static void launcher_cache_work_started(void *context)
{
    (void) context;
    /* Preserve the normal mark and safe-start hint. Only add status below
       the mark; a cache miss is not a separate error/recovery screen. */
    launcher_draw_text_at(165, 174, "PREPARING FASTER STARTUP...",
                          PSP_THEME_TEXT, 1);
    launcher_draw_text_at(162, 192, "FIRST START AFTER AN UPDATE",
                          PSP_THEME_TEXT_MUTED, 1);
    launcher_draw_text_at(189, 204, "MAY TAKE A MOMENT.",
                          PSP_THEME_TEXT_MUTED, 1);
    launcher_publish_prepared();
}

static bool launcher_boot_slot(
    const TilefinchInstallPaths *paths, TilefinchUpdateSlot slot, bool allow_module,
    bool fresh_install)
{
    char slot_dir[TILEFINCH_INSTALL_PATH_LIMIT];
    char eboot[TILEFINCH_INSTALL_PATH_LIMIT];
    if (!launcher_slot_path(paths, slot, slot_dir, sizeof(slot_dir))) {
        return false;
    }
    size_t directory_length = strlen(slot_dir);
    static const char suffix[] = "/EBOOT.PBP";
    if (directory_length + sizeof(suffix) > sizeof(eboot)) return false;
    memcpy(eboot, slot_dir, directory_length);
    memcpy(eboot + directory_length, suffix, sizeof(suffix));
    struct SceKernelLoadExecVSHParam cfw_parameters = {
        .size = sizeof(cfw_parameters),
        .args = strlen(eboot) + 1u,
        .argp = eboot,
        .key = "game",
        .unk5 = 0x10000
    };
    /*
     * The ordinary user-mode sceKernelLoadExec path cannot reliably start
     * another Memory Stick homebrew on post-1.xx firmware. Modern CFWs expose
     * this VSH memory-stick handoff specifically for games and homebrew.
     * A successful call does not return. Keep the ordinary call afterward
     * for PPSSPP and environments which implement only the standard API.
     */
#ifdef TILEFINCH_PSP_LAUNCHER_TIMING
    char arguments[TILEFINCH_INSTALL_PATH_LIMIT + PSP_BOOT_TIMING_ARGUMENT_BYTES];
    size_t path_bytes = strlen(eboot) + 1u;
    memcpy(arguments, eboot, path_bytes);
    cfw_parameters.args = path_bytes + PSP_BOOT_TIMING_ARGUMENT_BYTES;
    cfw_parameters.argp = arguments;
    uint64_t handoff_tick = 0;
    (void) psp_boot_timing_clock(&handoff_tick);
    psp_boot_timing_encode(arguments + path_bytes, (PspBootHandoffTiming) {
        launcher_process_entered_us, handoff_tick
    });
#endif
    if (allow_module && fresh_install && slot == TILEFINCH_UPDATE_SLOT_A) {
        char bundled[TILEFINCH_INSTALL_PATH_LIMIT];
        static const uint8_t digest[32] = TILEFINCH_PREPACKAGED_DIGEST;
        int n = snprintf(bundled, sizeof(bundled), "%s/%s", slot_dir,
                         TILEFINCH_PREPACKAGED_MODULE);
        if (n > 0 && (size_t)n < sizeof(bundled)
            && psp_boot_prepackaged_module(eboot, bundled,
                TILEFINCH_PREPACKAGED_PBP_BYTES, TILEFINCH_PREPACKAGED_MODULE_BYTES, digest)) {
            psp_boot_module_start(bundled, cfw_parameters.argp,
                cfw_parameters.args, launcher_retire_callbacks, NULL);
            /* A returned failure must not retry this optional copy next boot.
               The authoritative PBP remains available for ordinary startup. */
            (void)remove(bundled);
            /* A returned start can leave a parked consumer. Replace process;
               never attempt a second module or force-unload uncertain code. */
            goto ordinary_startup;
        }
    }
    char cache[TILEFINCH_INSTALL_PATH_LIMIT];
    char temporary[TILEFINCH_INSTALL_PATH_LIMIT];
    if (allow_module
        && psp_boot_cache_paths(paths->data_dir, cache, temporary, sizeof(cache))
        && psp_boot_cache_prepare(eboot, cache, temporary,
            launcher_boot_scratch, sizeof(launcher_boot_scratch),
            launcher_cache_space, launcher_cache_work_started,
            (void *)paths->data_dir) != PSP_BOOT_CACHE_UNAVAILABLE) {
        psp_boot_module_start(cache, cfw_parameters.argp,
            cfw_parameters.args, launcher_retire_callbacks, NULL);
        /* A returned start failed before heap retirement. Forget the optional
           copy so a recoverable load failure cannot persist on every boot. */
        psp_boot_cache_discard(paths->data_dir);
    }
ordinary_startup:;
    int cfw_result =
        sctrlKernelLoadExecVSHMs2(eboot, &cfw_parameters);
    struct SceKernelLoadExecParam fallback_parameters = {
        .size = sizeof(fallback_parameters),
        .args = strlen(eboot) + 1u,
        .argp = eboot,
        .key = "game"
    };
#ifdef TILEFINCH_PSP_LAUNCHER_TIMING
    fallback_parameters.args = cfw_parameters.args;
    fallback_parameters.argp = arguments;
    /* A failed CFW call is not part of the standard loader's interval. */
    (void) psp_boot_timing_clock(&handoff_tick);
    psp_boot_timing_encode(arguments + path_bytes, (PspBootHandoffTiming) {
        launcher_process_entered_us, handoff_tick
    });
#endif
    int fallback_result =
        sceKernelLoadExec(eboot, &fallback_parameters);
    char diagnostic[80];
    snprintf(
        diagnostic, sizeof(diagnostic),
        "HANDOFF FAILED: CFW %08X STANDARD %08X\n",
        (unsigned) cfw_result, (unsigned) fallback_result);
    launcher_puts(diagnostic);
    return false;
}

static bool launcher_hash_is_nonzero(const uint8_t digest[32])
{
    uint8_t aggregate = 0;
    for (size_t index = 0; index < 32; index++)
        aggregate |= digest[index];
    return aggregate != 0;
}

static bool launcher_verify_pending(
    const TilefinchInstallPaths *paths, const TilefinchUpdateRoot *root,
    const TilefinchUpdateState *state, TilefinchUpdateStatus *status)
{
    char slot_dir[TILEFINCH_INSTALL_PATH_LIMIT];
    if (!launcher_slot_path(
            paths, state->pending_slot, slot_dir, sizeof(slot_dir))) {
        if (status != NULL) *status = TILEFINCH_UPDATE_BAD_PATH;
        return false;
    }
    time_t now = time(NULL);
    bool installed_pair_valid = state->installed_sequence != 0
        && launcher_hash_is_nonzero(state->installed_sha256);
    bool developer_unsigned = state->candidate_sequence
        == TILEFINCH_UPDATE_DEVELOPER_SEQUENCE;
    TilefinchUpdateRoot trusted_root = {0};
    const TilefinchUpdateRoot *active_trusted_root = NULL;
    if (!developer_unsigned && root != NULL) {
        char active_slot_dir[TILEFINCH_INSTALL_PATH_LIMIT];
        if (launcher_slot_path(
                paths, state->active_slot, active_slot_dir,
                sizeof(active_slot_dir))
            && tilefinch_update_slot_verified_root(
                   active_slot_dir, root,
                   TILEFINCH_UPDATE_LAUNCHER_PROTOCOL, &trusted_root)) {
            active_trusted_root = &trusted_root;
        }
    }
    TilefinchUpdateSlotVerifyOptions options = {
        .embedded_root = developer_unsigned ? NULL : root,
        .trusted_root = developer_unsigned ? NULL : active_trusted_root,
        .now_unix = now > 0 ? (uint64_t) now : 0,
        .clock_valid = now > 0,
        .launcher_protocol = TILEFINCH_UPDATE_LAUNCHER_PROTOCOL,
        .installed_sequence = state->installed_sequence,
        .installed_package_sha256 = state->installed_sha256,
        .installed_sequence_valid = state->installed_sequence != 0,
        .installed_pair_valid = installed_pair_valid,
        .allow_downgrade = state->candidate_downgrade,
        .trust = developer_unsigned
            ? TILEFINCH_UPDATE_TRUST_DEVELOPER_UNSIGNED
            : TILEFINCH_UPDATE_TRUST_SIGNED,
        .pending_state = state
    };
    TilefinchUpdateStatus result = tilefinch_update_verify_slot(
        slot_dir, &options, NULL);
    if (status != NULL) *status = result;
    return result == TILEFINCH_UPDATE_OK;
}

static uint32_t launcher_wait_pressed(unsigned milliseconds)
{
    SceCtrlData previous = {0};
    sceCtrlReadBufferPositive(&previous, 1);
    unsigned elapsed = 0;
    while (elapsed < milliseconds) {
        SceCtrlData current = {0};
        sceCtrlReadBufferPositive(&current, 1);
        uint32_t pressed = current.Buttons & ~previous.Buttons;
        if (pressed != 0) return pressed;
        previous = current;
        sceKernelDelayThread(16000);
        elapsed += 16;
    }
    return 0;
}

static bool launcher_sample_button(uint32_t button, bool *held)
{
    SceCtrlData current = {0};
    int samples = sceCtrlPeekBufferPositive(&current, 1);
    if (samples <= 0) return false;
    if (held != NULL && (current.Buttons & button) != 0) *held = true;
    return true;
}

static bool launcher_finish_safe_start_window(
    uint32_t button, uint64_t started_us, bool held,
    bool sample_observed)
{
    for (;;) {
        sample_observed = launcher_sample_button(button, &held)
            || sample_observed;
        uint64_t now_us = (uint64_t) sceKernelGetSystemTimeWide();
        uint64_t elapsed_us = now_us >= started_us
            ? now_us - started_us : LAUNCHER_SAFE_START_MAXIMUM_US;
        if (elapsed_us >= LAUNCHER_SAFE_START_WINDOW_US
            && sample_observed) return held;
        if (elapsed_us >= LAUNCHER_SAFE_START_MAXIMUM_US) {
            /* Failing open preserves ordinary boot if the controller service
               itself is unavailable; a healthy service normally satisfies
               this on the first sample, keeping the fast 80 ms path. */
            printf("tilefinch-launcher: safe-start controller sample "
                   "unavailable\n");
            return held;
        }
        uint64_t remaining_us =
            LAUNCHER_SAFE_START_MAXIMUM_US - elapsed_us;
        unsigned delay_us = remaining_us < LAUNCHER_SAFE_START_POLL_US
            ? (unsigned) remaining_us : LAUNCHER_SAFE_START_POLL_US;
        if (delay_us != 0u) sceKernelDelayThread(delay_us);
    }
}

static bool launcher_recover(
    const TilefinchInstallPaths *paths, TilefinchUpdateState *state)
{
    launcher_clear();
    /* The heading takes the accent the way a panel title does in the
       browser; the body stays on TEXT. Lines are kept inside the 38 columns
       the 2x glyphs give at this margin, so nothing hard-wraps mid-word. */
    launcher_draw_text_at(
        20, 24, "TILEFINCH SAFE START", PSP_THEME_ACCENT_MIDNIGHT, 2);
    launcher_text_x = 20;
    launcher_text_y = 60;
    launcher_puts(
        "The new version did not finish\n"
        "its first start. Your current\n"
        "version is still safe.\n\n"
        "X        TRY UPDATE AGAIN\n"
        "SQUARE   DISCARD UPDATE\n"
        "O        START CURRENT VERSION\n"
        "Starting the current version\n"
        "in 10 seconds. To choose later:\n"
        "Settings - Updates -\n"
        "Version and update.\n");
    /*
     * Never leave a user staring at a blind recovery timeout if the display
     * service rejected the mode or frame. In that case the safe default is
     * immediate handoff to the known-good slot.
     */
    unsigned wait_ms =
        launcher_frame_visible && psp_display_healthy(&launcher_display)
        ? 10000u : 0u;
    uint32_t pressed = launcher_wait_pressed(wait_ms);
    if (pressed & PSP_CTRL_CROSS) {
        TilefinchUpdateState next = *state;
        if (tilefinch_update_state_retry_trial(&next)
            && tilefinch_update_journal_store(
                   paths->data_dir, &next, NULL, NULL)) {
            *state = next;
            return true;
        }
    } else if (pressed & PSP_CTRL_SQUARE) {
        TilefinchUpdateState next = *state;
        if (tilefinch_update_state_discard_trial(&next)
            && tilefinch_update_journal_store(
                   paths->data_dir, &next, NULL, NULL)) {
            *state = next;
        }
    } else if (wait_ms != 0u) {
        /* O or the timeout on a screen the user saw: ask once. Later boots
           of this trial start the current version normally and the
           browser's Update page offers the same two choices. */
        (void) tilefinch_update_decline_store(
            paths->data_dir, state, NULL, NULL);
    }
    return false;
}

int main(int argc, char **argv)
{
    (void) argc;
#ifdef TILEFINCH_PSP_LAUNCHER_TIMING
    uint64_t launcher_entered_us =
        (uint64_t) sceKernelGetSystemTimeWide();
    (void) psp_boot_timing_clock(&launcher_process_entered_us);
    LauncherTiming launcher_timing = {
        .entered_us = launcher_entered_us,
        .previous_us = launcher_entered_us
    };
#endif
    launcher_setup_callbacks();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    (void) launcher_screen_init();
    launcher_present_splash();
    uint64_t safe_start_started_us =
        (uint64_t) sceKernelGetSystemTimeWide();
    bool recovery_button = false;
    bool controller_sample_observed = launcher_sample_button(
        PSP_CTRL_LTRIGGER, &recovery_button);
    LAUNCHER_TIMING_MARK("splash-presented");
    /* Boost to 333/166 MHz after the splash is visible so first scanout stays
       immediate, and overlap the ~150 ms PLL lock with the safe-start window.
       Skip the call when already at 333/166 MHz: scePowerSetClockFrequency
       still blocks ~150 ms even when the frequency does not change. */
    if (scePowerGetCpuClockFrequency() != 333
        || scePowerGetBusClockFrequency() != 166) {
        (void) scePowerSetClockFrequency(333, 333, 166);
    }

    const char *argv0 = argv != NULL && argv[0] != NULL
        ? argv[0] : "EBOOT.PBP";
    TilefinchInstallPaths paths;
    if (!tilefinch_install_paths_derive_launcher(argv0, &paths)) {
        launcher_puts("COULD NOT LOCATE THE TILEFINCH INSTALL.\n");
        launcher_wait_pressed(30000);
        sceKernelExitGame();
        return 1;
    }
    (void) mkdir(paths.data_dir, 0777);
    /* Signature verification calls psa_crypto_init(), which seeds PSA's RNG
       from the entropy source even though verifying never draws from it.
       This process creates no secrets, so a device whose timing jitter
       earns too little credit must still be able to verify and boot. No
       seed file: the browser owns that. */
    psp_entropy_configure(NULL, PSP_ENTROPY_PERMIT_UNCREDITED, NULL);

    TilefinchUpdateState state;
    bool fresh_install = !tilefinch_update_journal_load(paths.data_dir, &state, NULL);
    if (fresh_install) {
        memset(&state, 0, sizeof(state));
        state.generation = 1;
        state.active_slot = TILEFINCH_UPDATE_SLOT_A;
        state.installed_sequence = TILEFINCH_RELEASE_SEQUENCE;
        /* A first-install boot does not need durable state to choose slot A.
           Avoid a synchronous Memory Stick device flush in the launch path;
           the first update transaction persists this same default before it
           can stage a trial. */
    }
    LAUNCHER_TIMING_MARK("journal-ready");
    recovery_button = launcher_finish_safe_start_window(
        PSP_CTRL_LTRIGGER, safe_start_started_us, recovery_button,
        controller_sample_observed);
    LAUNCHER_TIMING_MARK("safe-start-sampled");

    if (recovery_button) {
        launcher_clear();
        launcher_puts(
            !tilefinch_update_state_previous_usable(&state)
                ? "SAFE START: NO PREVIOUS VERSION YET\n"
                : "SAFE START: PREVIOUS VERSION SELECTED\n");
    }
    TilefinchUpdateRoot root;
    bool have_root = tilefinch_update_embedded_root(&root);
    TilefinchUpdateStatus verify_status = TILEFINCH_UPDATE_BAD_KEY;
    bool pending_is_developer = state.candidate_sequence
        == TILEFINCH_UPDATE_DEVELOPER_SEQUENCE;
    bool pending_verified = state.trial == TILEFINCH_UPDATE_TRIAL_PENDING
        && (have_root || pending_is_developer)
        && launcher_verify_pending(
               &paths, have_root ? &root : NULL, &state, &verify_status);
    TilefinchUpdateSlot slot = state.active_slot;
    bool retry_declined = state.trial == TILEFINCH_UPDATE_TRIAL_STARTED
        && tilefinch_update_decline_recorded(paths.data_dir, &state);
    TilefinchUpdateBootAction action = tilefinch_update_boot_decide(
        &state, recovery_button, pending_verified, retry_declined, &slot);
    LAUNCHER_TIMING_MARK("update-decision");

    if (action == TILEFINCH_UPDATE_BOOT_START_TRIAL) {
        launcher_puts(
            pending_is_developer
                ? "UNSIGNED DEVELOPER FILES: OK\nSTARTING TRIAL...\n"
                : "VERIFYING UPDATE: OK\nSTARTING TRIAL...\n");
        TilefinchUpdateState next = state;
        if (tilefinch_update_state_start_trial(&next)
            && tilefinch_update_journal_store(
                   paths.data_dir, &next, NULL, NULL)) {
            state = next;
        } else {
            launcher_puts("COULD NOT RECORD UPDATE TRIAL.\n"
                          "STARTING CURRENT VERSION...\n");
            slot = state.active_slot;
            action = TILEFINCH_UPDATE_BOOT_ACTIVE;
            sceKernelDelayThread(1500000);
        }
    } else if (state.trial == TILEFINCH_UPDATE_TRIAL_PENDING
               && !pending_verified) {
        launcher_puts("UPDATE REJECTED: ");
        launcher_puts(tilefinch_update_status_name(verify_status));
        launcher_puts("\nSTARTING CURRENT VERSION...\n");
        TilefinchUpdateState next = state;
        if (tilefinch_update_state_discard_trial(&next)
            && tilefinch_update_journal_store(
                   paths.data_dir, &next, NULL, NULL)) {
            state = next;
        }
        slot = state.active_slot;
        action = TILEFINCH_UPDATE_BOOT_ACTIVE;
        sceKernelDelayThread(1500000);
    }
    if (action == TILEFINCH_UPDATE_BOOT_RECOVERY) {
        bool retry = launcher_recover(&paths, &state);
        slot = state.active_slot;
        if (retry) {
            TilefinchUpdateStatus retry_status = TILEFINCH_UPDATE_BAD_KEY;
            bool retry_is_developer = state.candidate_sequence
                == TILEFINCH_UPDATE_DEVELOPER_SEQUENCE;
            bool retry_verified = (have_root || retry_is_developer)
                && launcher_verify_pending(
                       &paths, have_root ? &root : NULL, &state,
                       &retry_status);
            bool retry_started = false;
            if (retry_verified) {
                TilefinchUpdateState next = state;
                retry_started =
                    tilefinch_update_state_start_trial(&next)
                    && tilefinch_update_journal_store(
                           paths.data_dir, &next, NULL, NULL);
                if (retry_started) state = next;
                else retry_status = TILEFINCH_UPDATE_IO;
            }
            if (retry_started) {
                launcher_puts(
                    retry_is_developer
                        ? "UNSIGNED DEVELOPER FILES: OK\n"
                          "STARTING TRIAL...\n"
                        : "VERIFYING UPDATE: OK\nSTARTING TRIAL...\n");
                slot = state.pending_slot;
            } else {
                launcher_puts("UPDATE RETRY REJECTED: ");
                launcher_puts(
                    tilefinch_update_status_name(retry_status));
                launcher_puts("\nSTARTING CURRENT VERSION...\n");
                if (!retry_verified
                    && state.trial == TILEFINCH_UPDATE_TRIAL_PENDING) {
                    TilefinchUpdateState next = state;
                    if (tilefinch_update_state_discard_trial(&next)
                        && tilefinch_update_journal_store(
                               paths.data_dir, &next, NULL, NULL)) {
                        state = next;
                    }
                }
                slot = state.active_slot;
                sceKernelDelayThread(1500000);
            }
        }
    }
    LAUNCHER_TIMING_MARK("handoff");
    /* Recovery and pre-held L always use the authoritative PBP directly.
       A full/read-only card or a broken derived cache cannot block rollback.
       They also remove the derived copies: a copy that loads but never
       reaches the browser would otherwise wedge every ordinary boot after
       this one. The next ordinary boot prepares the cache again. */
    bool fast_start =
        tilefinch_update_boot_allows_fast_start(recovery_button, action);
    if (!fast_start) {
        psp_boot_cache_discard(paths.data_dir);
        char slot_a[TILEFINCH_INSTALL_PATH_LIMIT];
        if (fresh_install
            && launcher_slot_path(
                   &paths, TILEFINCH_UPDATE_SLOT_A, slot_a, sizeof(slot_a)))
            (void) psp_boot_prepackaged_discard(slot_a);
    }
    if (!launcher_boot_slot(&paths, slot, fast_start, fresh_install)) {
        launcher_puts(
            "\nCould not start this slot.\n"
            "Hold L during startup to try the previous version.\n"
            "Press HOME to exit.\n");
        sceKernelSleepThreadCB();
    }
    return 0;
}
