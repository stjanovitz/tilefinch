/* Controller mapping, find/UI snapshot sync, screenshots, and small device
 * utilities shared by the browser EBOOT.
 */
#include "psp_app_internal.h"
#include "psp_app_probes.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/work_ledger.h"

#include "psp_app_modal.inc"

void psp_text_input_present(
    void *user, const uint16_t *frame, const PspUiState *ui)
{
    (void) user;
    psp_present(frame, ui);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Text entry owns its own controller loop, so the ordinary scripted
       frame-capture tap cannot observe it.  Keep one validation-only capture
       on host0: for real-device typography/layout checks without touching
       the Memory Stick.  A missing PSPLink host is a harmless failed fopen. */
    static bool text_entry_captured;
    if (!text_entry_captured && psp_input_script_running() && ui != NULL
        && ui->screen == PSP_UI_SCREEN_TEXT_ENTRY) {
        const uint16_t *presented = psp_display_front_buffer(&psp_display);
        text_entry_captured = presented != NULL
            && psp_dump_frame_strided_named(
                "host0:/psp-browser-script-dev.prx",
                "frame-danzeff-device.ppm", presented,
                PSP_DISPLAY_BUFFER_PIXELS, PSP_DISPLAY_STRIDE);
    }
#endif
}

/* Text entry (address bar, Find, a page field, the developer URL) runs
   its own pad and present loop on this thread. Under a loading scope the
   callback-thread supervisor is fenced out for that loop's life, as for a
   page dialog (psp_app_page_dialog.c): otherwise it repaints the loading
   page over the keyboard every 100 ms, takes the keyboard's presses as page
   input (a Circle character stops the load) and composes beside it. The
   load is not pumped meanwhile, so that time is paused out of its watchdog.
   A page dialog's prompt keyboard runs inside the dialog's own fence, which
   does this bookkeeping itself. */
static uint64_t psp_text_entry_opened_us;

bool psp_text_input_modal_begin(void *user)
{
    (void) user;
    if (psp_presentation_fence_held_here()
        || !psp_presentation_fence_acquire()) return false;
    psp_text_entry_opened_us = (uint64_t) sceKernelGetSystemTimeWide();
    return true;
}

void psp_text_input_modal_end(void *user, bool begun)
{
    if (!begun) return;
    PspInteractiveState *interactive = user;
    PspNavigationCooperate *cooperate = &psp_navigation_cooperate;
    /* The button that closed the keyboard is still held: the supervisor
       takes it as already seen, so it cannot also act on the page. */
    SceCtrlData pad = {0};
    uint32_t still = sceCtrlPeekBufferPositive(&pad, 1) > 0 ? pad.Buttons : 0;
    uint64_t now_us = (uint64_t) sceKernelGetSystemTimeWide();
    cooperate->supervisor_previous_buttons = still;
    cooperate->fallback_previous_buttons = still;
    cooperate->last_checkpoint_us = now_us;
    if (interactive != NULL && now_us > psp_text_entry_opened_us)
        psp_navigation_watchdog_pause(&interactive->navigation_watchdog,
                                      now_us - psp_text_entry_opened_us);
    psp_presentation_fence_release(true);
}

_Static_assert(PSP_UI_FIND_QUERY_LIMIT == TILEFINCH_FIND_QUERY_LIMIT,
               "PSP find UI and engine query limits must agree");

void psp_find_view_update(PspUiFindView *view,
                                 const TilefinchFindResult *snapshot)
{
    if (view == NULL || snapshot == NULL) return;
    /* A supervised Find bar draws this view from the callback thread. */
    bool held = psp_presentation_fence_acquire();
    memset(view, 0, sizeof(*view));
    snprintf(view->query, sizeof(view->query), "%s", snapshot->query);
    view->match_count = snapshot->count;
    view->selected = snapshot->selected;
    view->truncated = snapshot->truncated;
    view->wrapped = snapshot->wrapped;
    psp_presentation_fence_release(held);
}

void psp_find_sync(TilefinchView *owner, PspUiState *ui,
                          PspUiFindView *view)
{
    if (ui == NULL || ui->screen != PSP_UI_SCREEN_FIND) return;
    TilefinchFindResult snapshot = {0};
    if (!tilefinch_view_find(owner, NULL, 0, &snapshot)) {
        psp_ui_clear_find(ui);
        return;
    }
    psp_find_view_update(view, &snapshot);
    psp_ui_set_find(ui, view);
}


size_t psp_text_input_prepare_voice(void *user)
{
    PspVoicePrepareContext *context = user;
    TilefinchView *owner = context == NULL ? NULL : context->view;
    /* Closing the full-screen player normally retains a complete paused
       decoder for instant replay. Voice is the exceptional memory-pressure
       path: its fixed acoustic model needs that contiguous space more than a
       hidden player needs a fast replay. Never evict visible playback. */
    bool media_reclaimed = context != NULL
        && psp_media_reclaim_hidden_pipeline(context->media);
    /* Voice may be requested while deferred images, a page fetch, or the HOME
       preconnect still owns PSP socket descriptors. Cancel those handles
       before APCTL/Inet teardown: desktop sockets tolerate the old ordering,
       but real firmware can otherwise leave the network libraries only
       partially terminated and the voice allocation still fragmented. */
    size_t cancelled_network = tilefinch_view_cancel_network(
        owner, "voice input memory reclaim");
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    fetch_preconnect_cancel("voice-memory-reclaim");
#endif
    BrowserOptionalMemoryReclaim reclaim = {0};
    if (!context || !tilefinch_view_reclaim_now(context->view, &reclaim)) return 0;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    /*
     * PSP networking modules retain roughly 640 KiB in the same kernel/user
     * partition from which sceKernelCreateThread must allocate its stack.
     * A real PSP-3000 run showed 80 KiB as the largest block after networking,
     * versus the voice worker's deliberately conservative 256 KiB stack.
     * Voice capture has no concurrent transfer, so unload the idle network
     * stack without touching the incumbent page. The next navigation follows
     * the normal bounded reconnect path, and navigation already evicts the
     * resident voice model before reconnecting.
     */
    if (context != NULL && context->network != NULL
        && psp_network_lifecycle_started(
               context->network_lifecycle)) {
        psp_network_lifecycle_request(
            context->network_lifecycle,
            PSP_NETWORK_REQUEST_VOICE_INHIBIT, true, 0,
            context->network, PSP_NETWORK_SUPERVISOR_STOPPING,
            "voice-off");
        bool network_unloaded =
            psp_shutdown_network_logged(context->network);
        printf(
            "tilefinch-voice-reclaim: network=%s "
            "requests-cancelled=%zu system-free=%u system-largest=%u\n",
            network_unloaded ? "unloaded" : "retained-busy",
            cancelled_network,
            sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    }
#endif
    printf(
        "tilefinch-voice-reclaim: total=%zu fonts=%zu js=%zu http=%zu "
        "render=%zu "
        "media=%d "
        "network-cancelled=%zu budget_remaining=%zu\n",
        reclaim.total_bytes, reclaim.font_staging_bytes,
        reclaim.javascript_bytes,
        reclaim.session_cache_bytes, reclaim.render_cache_bytes,
        media_reclaimed ? 1 : 0,
        cancelled_network,
        tilefinch_view_free_bytes(owner));
    return reclaim.total_bytes;
}

uint32_t psp_ui_buttons(uint32_t buttons)
{
    uint32_t mapped = 0;
    if (buttons & PSP_CTRL_UP) mapped |= PSP_UI_BUTTON_UP;
    if (buttons & PSP_CTRL_DOWN) mapped |= PSP_UI_BUTTON_DOWN;
    if (buttons & PSP_CTRL_LEFT) mapped |= PSP_UI_BUTTON_LEFT;
    if (buttons & PSP_CTRL_RIGHT) mapped |= PSP_UI_BUTTON_RIGHT;
    if (buttons & PSP_CTRL_CROSS) mapped |= PSP_UI_BUTTON_CONFIRM;
    if (buttons & PSP_CTRL_CIRCLE) mapped |= PSP_UI_BUTTON_CANCEL;
    if (buttons & PSP_CTRL_TRIANGLE) mapped |= PSP_UI_BUTTON_TOOLBAR;
    if (buttons & PSP_CTRL_SQUARE) mapped |= PSP_UI_BUTTON_RELOAD;
    if (buttons & PSP_CTRL_LTRIGGER) mapped |= PSP_UI_BUTTON_PAGE_UP;
    if (buttons & PSP_CTRL_RTRIGGER) mapped |= PSP_UI_BUTTON_PAGE_DOWN;
    if (buttons & PSP_CTRL_START) mapped |= PSP_UI_BUTTON_ADDRESS;
    if (buttons & PSP_CTRL_SELECT) mapped |= PSP_UI_BUTTON_MENU;
    return mapped;
}

uint32_t psp_gamepad_standard_ui_buttons(uint32_t buttons)
{
    uint32_t mapped = 0;
#define MAP_GAMEPAD(psp_button, standard_button) do { \
    if ((buttons & (psp_button)) != 0) \
        mapped |= UINT32_C(1) << (standard_button); \
} while (0)
    MAP_GAMEPAD(PSP_UI_BUTTON_CONFIRM, TILEFINCH_GAMEPAD_BUTTON_PRIMARY);
    MAP_GAMEPAD(PSP_UI_BUTTON_CANCEL, TILEFINCH_GAMEPAD_BUTTON_SECONDARY);
    MAP_GAMEPAD(PSP_UI_BUTTON_RELOAD, TILEFINCH_GAMEPAD_BUTTON_TERTIARY);
    MAP_GAMEPAD(PSP_UI_BUTTON_TOOLBAR, TILEFINCH_GAMEPAD_BUTTON_QUATERNARY);
    MAP_GAMEPAD(PSP_UI_BUTTON_PAGE_UP,
                TILEFINCH_GAMEPAD_BUTTON_LEFT_SHOULDER);
    MAP_GAMEPAD(PSP_UI_BUTTON_PAGE_DOWN,
                TILEFINCH_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    MAP_GAMEPAD(PSP_UI_BUTTON_MENU, TILEFINCH_GAMEPAD_BUTTON_SELECT);
    MAP_GAMEPAD(PSP_UI_BUTTON_ADDRESS, TILEFINCH_GAMEPAD_BUTTON_START);
    MAP_GAMEPAD(PSP_UI_BUTTON_UP, TILEFINCH_GAMEPAD_BUTTON_DPAD_UP);
    MAP_GAMEPAD(PSP_UI_BUTTON_DOWN, TILEFINCH_GAMEPAD_BUTTON_DPAD_DOWN);
    MAP_GAMEPAD(PSP_UI_BUTTON_LEFT, TILEFINCH_GAMEPAD_BUTTON_DPAD_LEFT);
    MAP_GAMEPAD(PSP_UI_BUTTON_RIGHT, TILEFINCH_GAMEPAD_BUTTON_DPAD_RIGHT);
#undef MAP_GAMEPAD
    return mapped;
}

uint32_t psp_controller_take_latched_pressed(void)
{
    /* The browser loop and callback supervisor hand controller ownership
       back and forth. Never let their scope boundary turn ReadLatch into a
       blocking two-reader race: a losing caller falls back to current-state
       sampling and the winner retains every accumulated transition. */
    static volatile unsigned latch_reader;
    if (!__sync_bool_compare_and_swap(&latch_reader, 0u, 1u)) return 0;
    SceCtrlLatch pending = {0};
    SceCtrlLatch consumed = {0};
    uint32_t pressed = 0;
    if (sceCtrlPeekLatch(&pending) > 0
        && sceCtrlReadLatch(&consumed) > 0) {
        pressed = psp_ui_buttons(consumed.uiMake);
    }
    __sync_synchronize();
    latch_reader = 0;
    return pressed;
}

PspUiInput psp_ui_input(const SceCtrlData *pad,
                               uint32_t previous_buttons,
                               unsigned elapsed_ms)
{
    uint32_t held = pad == NULL ? 0 : psp_ui_buttons(pad->Buttons);
    PspUiInput input = {
        .held = held,
        .pressed = held & ~previous_buttons,
        .analog_x = pad == NULL ? 128 : pad->Lx,
        .analog_y = pad == NULL ? 128 : pad->Ly,
        .elapsed_ms = elapsed_ms
    };
    return input;
}

const char *psp_ui_action_acknowledgement(PspUiAction action)
{
    switch (action) {
        case PSP_UI_ACTION_ACTIVATE: return "ACTION RECEIVED - OPENING...";
        case PSP_UI_ACTION_SUBMIT_FOCUSED_TEXT:
            return "ENTER RECEIVED...";
        case PSP_UI_ACTION_BACK: return "BACK RECEIVED - OPENING...";
        case PSP_UI_ACTION_FORWARD:
            return "FORWARD RECEIVED - OPENING...";
        case PSP_UI_ACTION_RELOAD: return "RELOAD RECEIVED - STARTING...";
        case PSP_UI_ACTION_TOGGLE_READER:
        case PSP_UI_ACTION_TOGGLE_BASIC:
        case PSP_UI_ACTION_PICK_HISTORY:
        case PSP_UI_ACTION_RESUME_READING:
        case PSP_UI_ACTION_JUMP_HEADING:
        case PSP_UI_ACTION_LOAD_IMAGES:
        case PSP_UI_ACTION_OPEN_FEED:
        case PSP_UI_ACTION_TOGGLE_READER_SITE:
            return NULL;
        case PSP_UI_ACTION_RECOVERY_READER:
            return "TRYING READER MODE...";
        case PSP_UI_ACTION_RECOVERY_DISABLE_JAVASCRIPT:
            return "DISABLING JAVASCRIPT AND RETRYING...";
        case PSP_UI_ACTION_RECOVERY_AUDIO_ONLY:
            return "TRYING AUDIO-ONLY...";
        case PSP_UI_ACTION_RECOVERY_LOWER_QUALITY:
            return "TRYING LOWER VIDEO QUALITY...";
        case PSP_UI_ACTION_RECOVERY_RETURN:
            return "RETURNING TO LAST PAGE...";
        case PSP_UI_ACTION_RECOVERY_BASIC:
            return NULL;
        case PSP_UI_ACTION_RECOVERY_RELOAD_BASIC:
            return "RELOADING IN BASIC VIEW...";
        case PSP_UI_ACTION_TRY_FULL_PAGE:
            return "LOADING FULL PAGE...";
        case PSP_UI_ACTION_OPEN_ADDRESS: return "OPENING ADDRESS INPUT...";
        case PSP_UI_ACTION_OPEN_FIND:
        case PSP_UI_ACTION_FIND_EDIT:
        case PSP_UI_ACTION_FIND_PREVIOUS:
        case PSP_UI_ACTION_FIND_NEXT:
        case PSP_UI_ACTION_FIND_CLOSE:
            return NULL;
        case PSP_UI_ACTION_OPEN_VOICE_ADDRESS:
            return "STARTING EXPERIMENTAL VOICE INPUT...";
        case PSP_UI_ACTION_VOICE_FOCUSED_TEXT:
            return "STARTING EXPERIMENTAL VOICE INPUT...";
        case PSP_UI_ACTION_HOME: return "OPENING HOME...";
        case PSP_UI_ACTION_HOME_ACTIVATE: return "OPENING...";
        case PSP_UI_ACTION_SAVE_FOR_LATER: return "SAVING ARTICLE...";
        case PSP_UI_ACTION_INSTALL_OFFLINE_APP:
            return "PREPARING INSTALL PREVIEW...";
        case PSP_UI_ACTION_CONFIRM_OFFLINE_APP:
            return "INSTALLING OFFLINE APP...";
        case PSP_UI_ACTION_CANCEL_OFFLINE_APP: return NULL;
        case PSP_UI_ACTION_RECOMPILE_OFFLINE_APP:
            return "RECOMPILING OFFLINE APP...";
        case PSP_UI_ACTION_OPEN_OFFLINE_APP_ANYWAY: return "OPENING...";
        case PSP_UI_ACTION_SHOW_OFFLINE: return "OPENING OFFLINE LIBRARY...";
        case PSP_UI_ACTION_SHOW_DOWNLOADS: return "OPENING DOWNLOADS...";
        case PSP_UI_ACTION_SHOW_SCREENSHOTS: return "OPENING SCREENSHOTS...";
        case PSP_UI_ACTION_TOGGLE_BOOKMARK:
            return "UPDATING BOOKMARKS...";
        case PSP_UI_ACTION_SWITCH_TAB: return "OPENING TAB...";
        case PSP_UI_ACTION_NEW_TAB: return "OPENING NEW TAB...";
        case PSP_UI_ACTION_CLOSE_TAB: return "CLOSING TAB...";
        case PSP_UI_ACTION_SHOW_BOOKMARKS:
            return "OPENING BOOKMARKS...";
        case PSP_UI_ACTION_SHOW_HOMEPAGE:
            return "OPENING MY HOMEPAGE...";
        case PSP_UI_ACTION_SHOW_HISTORY: return "OPENING HISTORY...";
        case PSP_UI_ACTION_SCREENSHOT: return NULL;
        case PSP_UI_ACTION_CHECK_WIFI_SIGN_IN:
            return "CHECKING WI-FI SIGN-IN...";
        case PSP_UI_ACTION_BUILD_DIAGNOSTIC_QR:
            return "BUILDING DIAGNOSTIC QR...";
        case PSP_UI_ACTION_DIAGNOSTIC_QR_PREVIOUS:
        case PSP_UI_ACTION_DIAGNOSTIC_QR_NEXT:
        case PSP_UI_ACTION_DIAGNOSTIC_QR_PART_PREVIOUS:
        case PSP_UI_ACTION_DIAGNOSTIC_QR_PART_NEXT:
        case PSP_UI_ACTION_CLOSE_DIAGNOSTIC_QR:
            return NULL;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        case PSP_UI_ACTION_POWER_TEST: return "POWER TEST CHANGING...";
        case PSP_UI_ACTION_MEDIA_TEST: return "VIDEO TEST STARTING...";
#else
        /* Only the validation build's test menu raises these
           (TILEFINCH_PSP_POWER_TEST_MENU in psp_ui_internal.h). */
        case PSP_UI_ACTION_POWER_TEST:
        case PSP_UI_ACTION_MEDIA_TEST:
            return NULL;
#endif
        case PSP_UI_ACTION_EDIT_SEARCH_URL:
            return "OPENING ADDRESS INPUT...";
        case PSP_UI_ACTION_EDIT_DEVELOPER_URL:
            return "OPENING DEVELOPER URL INPUT...";
        case PSP_UI_ACTION_SET_VIDEO_DECODER: return NULL;
        case PSP_UI_ACTION_EXIT: return "EXIT RECEIVED...";
        case PSP_UI_ACTION_FOCUS_PREVIOUS:
        case PSP_UI_ACTION_FOCUS_NEXT:
        case PSP_UI_ACTION_FOCUS_UP:
        case PSP_UI_ACTION_FOCUS_DOWN:
        case PSP_UI_ACTION_FOCUS_LEFT:
        case PSP_UI_ACTION_FOCUS_RIGHT:
        case PSP_UI_ACTION_PAGE_UP:
        case PSP_UI_ACTION_PAGE_DOWN:
        case PSP_UI_ACTION_SCROLL_TOP:
        case PSP_UI_ACTION_SCROLL_BOTTOM:
        case PSP_UI_ACTION_NONE:
        default:
            return NULL;
    }
}

bool psp_present_action_ack(const uint16_t *frame, PspUiState *ui,
                           PspUiAction action, const char *message,
                           uint64_t input_started_us)
{
    (void) input_started_us;
    if (frame == NULL || ui == NULL || message == NULL) return false;
    (void) psp_ui_set_page_activation(ui, action == PSP_UI_ACTION_ACTIVATE);
    psp_ui_show_status(ui, message, 90);
    bool shown = psp_present_internal(frame, ui, true);
    if (!shown) return false;
    printf("tilefinch-input-ack: action=%s immediate=yes\n",
           psp_ui_action_name(action));
    TF_PROBE(psp_app_activation_feedback(
        ui->page_activation_busy, input_started_us));
    return true;
}

#define PSP_SCREENSHOT_LIST_LIMIT 32u
#define PSP_SCREENSHOT_NAME_LIMIT 80u
#define PSP_SCREENSHOT_SWEEP_ENTRY_LIMIT 128u
/* One 480x272 uncompressed PNG is about 385 KB and the temporary is the only
   copy in flight; 1 MB leaves room for the capture plus the directory work. */
#define PSP_SCREENSHOT_FREE_SPACE_BYTES (1024u * 1024u)

/*
 * True only when the free-space query succeeds AND reports less than one
 * capture's worth of room. A query that is unavailable is not treated as a
 * full stick: the capture goes ahead and any real failure is reported by the
 * writer instead of refusing on a guess.
 */
bool psp_screenshot_space_short(const char *directory)
{
    uint64_t available = 0;
    return directory != NULL
        && tilefinch_update_query_free_space(directory, &available)
        && available < PSP_SCREENSHOT_FREE_SPACE_BYTES;
}

static bool psp_screenshot_temporary_name(const char *name)
{
    if (name == NULL || strncmp(name, "tilefinch-", 10u) != 0) return false;
    size_t length = strnlen(name, PSP_SCREENSHOT_NAME_LIMIT);
    if (length < 19u || length >= PSP_SCREENSHOT_NAME_LIMIT
        || strcmp(name + length - 8u, ".png.tmp") != 0) return false;
    for (size_t at = 0; at < length; at++) {
        unsigned char ch = (unsigned char) name[at];
        if (!((ch >= 'a' && ch <= 'z')
              || (ch >= 'A' && ch <= 'Z')
              || (ch >= '0' && ch <= '9')
              || ch == '-' || ch == '.')) return false;
    }
    return true;
}

/*
 * Capture names are unique, so a crash mid-capture strands its `.png.tmp`
 * with nothing to overwrite it. Sweep those before the next capture. Only
 * names this writer could have produced are removed, and the walk is bounded
 * like the offline library's orphan sweep.
 */
static void psp_screenshot_sweep_temporaries(const char *directory)
{
    DIR *folder = opendir(directory);
    if (folder == NULL) return;
    size_t visited = 0;
    struct dirent *entry;
    while ((entry = readdir(folder)) != NULL) {
        if (++visited > PSP_SCREENSHOT_SWEEP_ENTRY_LIMIT) break;
        if (!psp_screenshot_temporary_name(entry->d_name)) continue;
        char path[SCREENSHOT_PNG_PATH_CAPACITY];
        int length = snprintf(
            path, sizeof(path), "%s/%s", directory, entry->d_name);
        if (length <= 0 || (size_t) length >= sizeof(path)) continue;
        (void) remove(path);
    }
    closedir(folder);
}


PspScreenshotDestination psp_screenshot_destination(
    const char *data_directory,
    char output[SCREENSHOT_PNG_PATH_CAPACITY])
{
    if (data_directory == NULL || data_directory[0] == '\0'
        || output == NULL) return PSP_SCREENSHOT_DESTINATION_UNAVAILABLE;
    char directory[SCREENSHOT_PNG_PATH_CAPACITY];
    int directory_length = snprintf(
        directory, sizeof(directory), "%s/screenshots", data_directory);
    if (directory_length <= 0
        || (size_t) directory_length >= sizeof(directory)
        || (mkdir(directory, 0777) != 0 && errno != EEXIST)) {
        return PSP_SCREENSHOT_DESTINATION_UNAVAILABLE;
    }
    /* Reclaim first, then ask how much room is left. */
    psp_screenshot_sweep_temporaries(directory);
    if (psp_screenshot_space_short(directory))
        return PSP_SCREENSHOT_DESTINATION_FULL;
    ScePspDateTime clock = {0};
    int clock_result = sceRtcGetCurrentClockLocalTime(&clock);
    unsigned tick = (unsigned) sceKernelGetSystemTimeLow();
    int length;
    if (clock_result >= 0) {
        length = snprintf(
            output, SCREENSHOT_PNG_PATH_CAPACITY,
            "%s/tilefinch-%04u%02u%02u-%02u%02u%02u-%08x.png",
            directory, clock.year, clock.month, clock.day,
            clock.hour, clock.minute, clock.second, tick);
    } else {
        length = snprintf(
            output, SCREENSHOT_PNG_PATH_CAPACITY,
            "%s/tilefinch-%08x.png", directory, tick);
    }
    return length > 0 && (size_t) length < SCREENSHOT_PNG_PATH_CAPACITY
        ? PSP_SCREENSHOT_DESTINATION_OK
        : PSP_SCREENSHOT_DESTINATION_UNAVAILABLE;
}

typedef struct {
    char name[PSP_SCREENSHOT_NAME_LIMIT];
    uint64_t bytes;
} PspScreenshotListEntry;

static bool psp_screenshot_name_valid(const char *name)
{
    if (name == NULL || strncmp(name, "tilefinch-", 10u) != 0) return false;
    size_t length = strnlen(name, PSP_SCREENSHOT_NAME_LIMIT);
    if (length < 15u || length >= PSP_SCREENSHOT_NAME_LIMIT
        || strcmp(name + length - 4u, ".png") != 0) return false;
    for (size_t at = 0; at < length; at++) {
        unsigned char ch = (unsigned char) name[at];
        if (!((ch >= 'a' && ch <= 'z')
              || (ch >= 'A' && ch <= 'Z')
              || (ch >= '0' && ch <= '9')
              || ch == '-' || ch == '.')) return false;
    }
    return true;
}

bool psp_app_view_screenshot(PspApp *app, const char *url)
{
    static const char prefix[] = "https://tilefinch.local/screenshots/view/";
    if (strncmp(url, prefix, sizeof(prefix) - 1u)) return false;
    const char *name = url + sizeof(prefix) - 1u;
    char path[SCREENSHOT_PNG_PATH_CAPACITY];
    if (psp_captive_portal_active(app->interactive)
        || tilefinch_view_in_portal(app->browser->view)
        || tilefinch_view_is_network_document(app->browser->view)
        || !tilefinch_view_document_matches(app->browser->view, "https://tilefinch.local/screenshots")
        || !psp_screenshot_name_valid(name)) return true;
    int n = snprintf(path, sizeof(path), "%s/screenshots/%s",
                     app->process->install_paths.data_dir, name);
    if (n <= 0 || (size_t) n >= sizeof(path) || !psp_app_image_file(app, path))
        psp_ui_show_status(&app->process->presentation.ui,
                           "SCREENSHOTS UNAVAILABLE", 180);
    return true;
}

static bool psp_screenshot_page_append(
    char *html, size_t capacity, size_t *used, const char *format, ...)
{
    if (html == NULL || used == NULL || *used >= capacity) return false;
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(
        html + *used, capacity - *used, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t) written >= capacity - *used) return false;
    *used += (size_t) written;
    return true;
}

bool psp_open_screenshot_list(
    PspBrowserResources *browser, const char *data_directory, bool push_history)
{
    if (!browser || !browser->view || !data_directory) return false;
    char directory[SCREENSHOT_PNG_PATH_CAPACITY];
    int directory_length = snprintf(
        directory, sizeof(directory), "%s/screenshots", data_directory);
    if (directory_length <= 0
        || (size_t) directory_length >= sizeof(directory)) return false;
    PspScreenshotListEntry entries[PSP_SCREENSHOT_LIST_LIMIT] = {{{0}, 0}};
    size_t count = 0;
    DIR *folder = opendir(directory);
    if (folder != NULL) {
        size_t visited = 0;
        struct dirent *entry;
        while (visited++ < 128u && count < PSP_SCREENSHOT_LIST_LIMIT
               && (entry = readdir(folder)) != NULL) {
            if (!psp_screenshot_name_valid(entry->d_name)) continue;
            PspScreenshotListEntry *retained = &entries[count];
            snprintf(retained->name, sizeof(retained->name), "%.*s",
                     (int) sizeof(retained->name) - 1, entry->d_name);
            char path[SCREENSHOT_PNG_PATH_CAPACITY];
            struct stat status;
            int path_length = snprintf(
                path, sizeof(path), "%s/%s", directory, entry->d_name);
            if (path_length <= 0 || (size_t) path_length >= sizeof(path)
                || stat(path, &status) != 0 || status.st_size < 0) continue;
            retained->bytes = (uint64_t) status.st_size;
            count++;
        }
        closedir(folder);
    }
    for (size_t at = 1; at < count; at++) {
        PspScreenshotListEntry moving = entries[at];
        size_t before = at;
        while (before != 0
               && strcmp(entries[before - 1u].name, moving.name) < 0) {
            entries[before] = entries[before - 1u];
            before--;
        }
        entries[before] = moving;
    }
    const size_t capacity = 24u * 1024u;
    Budget *budget = browser->budget;
    char *html = budget_malloc_category(
        budget, BUDGET_CATEGORY_SESSION, capacity);
    if (html == NULL) return false;
    size_t used = 0;
    bool okay = psp_screenshot_page_append(
        html, capacity, &used,
        "<!doctype html><meta name=viewport content=\"width=device-width\">"
        "<title>Screenshots</title><style>body{font:16px/1.4 sans-serif;"
        "margin:0;padding:14px;background:#f6f4ee;color:#202020}h1{font-size:"
        "22px}.shot{background:#fff;border:1px solid #ccc;border-radius:8px;"
        "padding:9px;margin:8px 0}.meta{color:#666;font-size:13px}</style>"
        "<h1>Screenshots</h1><p>Newest captures are listed first. "
        "Open a screenshot to view it.</p>");
    if (okay && count == 0)
        okay = psp_screenshot_page_append(
            html, capacity, &used, "<p>No screenshots saved yet.</p>");
    for (size_t at = 0; okay && at < count; at++) {
        okay = psp_screenshot_page_append(
            html, capacity, &used,
            "<section class=shot><a href=\"https://tilefinch.local/screenshots/view/%s\">"
            "<strong>%s</strong></a><div class=meta>"
            "%llu KB</div></section>", entries[at].name, entries[at].name,
            (unsigned long long) ((entries[at].bytes + 1023u) / 1024u));
    }
    if (okay)
        okay = tilefinch_view_commit_local_html(
            browser->view, "https://tilefinch.local/screenshots", html, used, push_history, true);
    budget_free(budget, html);
    return okay && tilefinch_view_refresh_page(browser->view, true);
}

const char *psp_media_action_name(PspUiMediaAction action)
{
    switch (action) {
        case PSP_UI_MEDIA_ACTION_PLAY_PAUSE: return "media-play-pause";
        case PSP_UI_MEDIA_ACTION_PREVIEW_SEEK:
            return "media-preview-seek";
        case PSP_UI_MEDIA_ACTION_CANCEL_SEEK_PREVIEW:
            return "media-cancel-seek-preview";
        case PSP_UI_MEDIA_ACTION_SEEK: return "media-seek";
        case PSP_UI_MEDIA_ACTION_RETRY: return "media-retry";
        case PSP_UI_MEDIA_ACTION_AUDIO_ONLY: return "media-audio-only";
        case PSP_UI_MEDIA_ACTION_LOWER_QUALITY: return "media-lower-quality";
        case PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK:
            return "media-select-audio-track";
        case PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK:
            return "media-select-subtitle-track";
        case PSP_UI_MEDIA_ACTION_ROTATE: return "media-rotate";
        case PSP_UI_MEDIA_ACTION_CLOSE: return "media-close";
        case PSP_UI_MEDIA_ACTION_NEXT: return "media-next";
        case PSP_UI_MEDIA_ACTION_PREVIOUS: return "media-previous";
        case PSP_UI_MEDIA_ACTION_AUTOMATIC_NEXT: return "media-automatic-next";
        case PSP_UI_MEDIA_ACTION_QUEUE_SELECT: return "media-queue-select";
        case PSP_UI_MEDIA_ACTION_QUEUE_RETRY: return "media-queue-retry";
        case PSP_UI_MEDIA_ACTION_SELECT_VIDEO: return "media-select-video";
        case PSP_UI_MEDIA_ACTION_NONE:
        default: return "media-none";
    }
}

void psp_app_capture_supervisor_media_intent(
    PspInteractiveState *interactive)
{
    if (interactive == NULL) return;
    PspUiMediaIntent intent = {0};
    if (!psp_navigation_cooperate_take_media_intent(&intent)) return;
    interactive->deferred_media_intent = intent;
    interactive->deferred_media_intent_pending = true;
}

void psp_app_refresh_supervisor_media(
    PspInteractiveState *interactive, PspUiMediaState *media_ui)
{
    if (interactive == NULL) return;
    PspUiMediaIntent intent = {0};
    if (!psp_work_cooperate_refresh_media(media_ui, &intent)) return;
    /* One entry, newest wins, exactly as the supervisor's own mailbox. */
    interactive->deferred_media_intent = intent;
    interactive->deferred_media_intent_pending = true;
}

bool psp_app_dispatch_deferred_media_intent(
    PspMediaSession *media, PspInteractiveState *interactive)
{
    if (media == NULL || interactive == NULL
        || !interactive->deferred_media_intent_pending) return false;
    if (!media->ui.visible) {
        interactive->deferred_media_intent_pending = false;
        interactive->deferred_media_intent = (PspUiMediaIntent) {0};
        return false;
    }
    /* A quality/transport retry may have torn down the old pipeline after the
       callback accepted a direction edge. Keep the one latest target until
       the replacement pipeline is usable; never ask request_seek to consume
       it against a NULL demuxer. */
    if (interactive->deferred_media_intent.action
            == PSP_UI_MEDIA_ACTION_PREVIEW_SEEK
        && media->playback == NULL
        && !psp_media_continuation_accepts_input(media)) return false;

    PspUiMediaIntent intent = interactive->deferred_media_intent;
    interactive->deferred_media_intent_pending = false;
    interactive->deferred_media_intent = (PspUiMediaIntent) {0};
    const char *action = psp_media_action_name(intent.action);
    uint32_t operation = psp_log_operation_begin(action);
    psp_media_execute_intent(media, intent);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    psp_input_script_observe_media(&intent, &media->ui);
#endif
    psp_log_operation_end(operation, action, "deferred");
    return intent.visual_changed
        || intent.action != PSP_UI_MEDIA_ACTION_NONE;
}

/* Files ship beside the EBOOT; derive their directory from argv[0]. */
bool psp_sibling_path(char *output, size_t size, const char *argv0,
                      const char *name)
{
    if (output == NULL || size == 0) return false;
    output[0] = '\0';
    if (name == NULL || name[0] == '\0') return false;
    const char *slash = argv0 == NULL ? NULL : strrchr(argv0, '/');
    int written = -1;
    if (slash == NULL) {
        written = snprintf(output, size, "%s", name);
    } else {
        size_t prefix = (size_t) (slash - argv0);
        if (prefix > (size_t) INT_MAX) return false;
        written = snprintf(output, size, "%.*s/%s", (int) prefix, argv0, name);
    }
    if (written <= 0 || (size_t) written >= size) {
        output[0] = '\0';
        return false;
    }
    return true;
}

#ifdef TILEFINCH_PSP_VALIDATION_LOG
static uint8_t psp_probe_file_scratch[4096];

bool psp_probe_file(
    const char *path, size_t maximum_bytes, size_t *size_out,
    uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES])
{
    if (path == NULL || size_out == NULL || digest == NULL
        || maximum_bytes == SIZE_MAX) return false;
    *size_out = 0;
    /* USBHostFS implements the PSP sceIo contract directly. Its libc stdio
       adapter is not reliable on every PSPLink build (a file can be visible
       to `ls host0:/` while seek/tell reports failure), so startup probes use
       the same native stat/read shape as the transport's CA loader. */
    SceIoStat file_stat;
    memset(&file_stat, 0, sizeof(file_stat));
    if (sceIoGetstat(path, &file_stat) < 0 || file_stat.st_size < 0
        || (uint64_t) file_stat.st_size > (uint64_t) maximum_bytes)
        return false;
    size_t size = (size_t) file_stat.st_size;
    SceUID file = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (file < 0) return false;
    TilefinchSha256 sha;
    tilefinch_sha256_init(&sha);
    size_t offset = 0;
    bool ok = true;
    while (offset < size) {
        size_t remaining = size - offset;
        size_t request = remaining < sizeof(psp_probe_file_scratch)
            ? remaining : sizeof(psp_probe_file_scratch);
        int count = sceIoRead(file, psp_probe_file_scratch, request);
        if (count <= 0) {
            ok = false;
            break;
        }
        if (!tilefinch_sha256_update(
                &sha, psp_probe_file_scratch, (size_t) count)) {
            ok = false;
            break;
        }
        offset += (size_t) count;
    }
    if (sceIoClose(file) < 0) ok = false;
    if (ok && offset == size) ok = tilefinch_sha256_final(&sha, digest);
    if (ok) *size_out = size;
    return ok;
}
#endif

void psp_config_warning(
    void *context, const char *path, size_t line_number, const char *key)
{
    (void) context;
    printf("tilefinch-config: ignored-key path=\"%s\" line=%zu "
           "key=\"%.*s\"\n",
           path, line_number, 80, key);
}

uint64_t psp_frame_hash(const uint16_t *frame, size_t pixels)
{
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < pixels; i++) {
        hash ^= frame[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

bool psp_dump_frame_strided_named(
    const char *argv0, const char *name, const uint16_t *frame,
    size_t pixels, size_t stride_pixels)
{
    if (name == NULL || frame == NULL
        || stride_pixels < PSP_SCREEN_WIDTH
        || stride_pixels > SIZE_MAX / (size_t) PSP_SCREEN_HEIGHT
        || pixels < stride_pixels * (size_t) PSP_SCREEN_HEIGHT)
        return false;
    char dump_path[768];
    if (!psp_sibling_path(dump_path, sizeof(dump_path), argv0, name))
        return false;
    FILE *dump = fopen(dump_path, "wb");
    if (dump == NULL) return false;
    bool okay = fprintf(
        dump, "P6\n%d %d\n255\n", PSP_SCREEN_WIDTH,
        PSP_SCREEN_HEIGHT) > 0;
    unsigned char row[PSP_SCREEN_WIDTH * 3];
    for (int y = 0; okay && y < PSP_SCREEN_HEIGHT; y++) {
        psp_log_heartbeat();
        for (int x = 0; x < PSP_SCREEN_WIDTH; x++) {
            uint16_t pixel = frame[
                (size_t) y * stride_pixels + (size_t) x];
            row[x * 3] = (unsigned char) (
                tilefinch_rgb565_red_code(pixel) * 255u / 31u);
            row[x * 3 + 1] = (unsigned char) (
                tilefinch_rgb565_green_code(pixel) * 255u / 63u);
            row[x * 3 + 2] = (unsigned char) (
                tilefinch_rgb565_blue_code(pixel) * 255u / 31u);
        }
        okay = fwrite(row, 1, sizeof(row), dump) == sizeof(row);
    }
    if (fflush(dump) != 0 || ferror(dump)) okay = false;
    if (fclose(dump) != 0) okay = false;
    return okay;
}

bool psp_dump_frame_named(
    const char *argv0, const char *name, const uint16_t *frame,
    size_t pixels)
{
    return psp_dump_frame_strided_named(
        argv0, name, frame, pixels, PSP_SCREEN_WIDTH);
}

void psp_content_blocker_restore_allowed_site_count(
    TilefinchSettings *profile, size_t count)
{
    while (tilefinch_settings_content_blocker_allowed_site_count(profile)
           > count) {
        size_t last = tilefinch_settings_content_blocker_allowed_site_count(
                          profile) - 1u;
        const char *site = tilefinch_settings_content_blocker_allowed_site(
            profile, last);
        char url[CONTENT_BLOCKER_HOST_LIMIT + 16u];
        if (site == NULL
            || snprintf(url, sizeof(url), "https://%s/", site)
                   >= (int) sizeof(url)
            || !tilefinch_settings_set_content_blocker_site_allowed(
                   profile, url, false)) break;
    }
}

void psp_sync_ui(PspUiState *ui, TilefinchView *page,
                        const TilefinchSettings *profile)
{
    TilefinchPageSnapshot view;
    TilefinchInteraction info;
    if (!ui || !tilefinch_view_page_snapshot(page, &view, &info)) return;
    psp_ui_set_page(ui, view.title, view.url, view.secure);
    /* The transport drops a pinned custom bundle when it first loads it if
       the file changed or became unreadable since boot validated it. */
    if (ui->custom_ca_bundle_active && !fetch_ca_bundle_pinned())
        psp_custom_roots_refused(ui);
    if (!view.loading) ui->basic_mode = view.basic_view;
    /* Try full page belongs to the page presented in Basic view by
       default; any other page shown since (an offline or native page, a
       restored tab) does not offer it. */
    const uint64_t document_id = info.document;
    if (ui->basic_default_page
        && !browser_basic_default_page_current(psp_app_basic_default(),
                                               document_id))
        ui->basic_default_page = 0u;
    ui->youtube_signin_continue = tilefinch_view_login_available(page);
    ui->microphone_live = tilefinch_media_capture_live();
    psp_ui_set_history(ui, view.can_go_back || info.can_jump_back,
                       view.can_go_forward);
    if (ui->screen != PSP_UI_SCREEN_PAGE_TOOLS || ui->captive_portal_active) {
        if (ui->outline_checked) tilefinch_view_dismiss_tools(page);
        ui->outline_checked = ui->outline_open = ui->images_manual = false;
        ui->history_open = ui->resume_percent = 0;
    } else if (!ui->outline_checked) {
        unsigned percent;
        ui->page_tools = tilefinch_view_tools(page, profile && !view.loading
            && tilefinch_settings_feed_mode(profile, view.url) != FEED_OFF, &percent);
        ui->outline_checked = true;
        ui->images_manual = info.images_manual;
        ui->resume_percent = percent;
    }
    psp_ui_set_scroll(ui, view.scroll_y, view.maximum_scroll_y);
    _Static_assert(sizeof(ui->focus_label) == sizeof(view.focus_label),
                   "focus labels must fit the native snapshot");
    psp_link_sync_focus(ui, page, &view, document_id);
    if (profile != NULL) {
        bool show_details = ui->screen == PSP_UI_SCREEN_PAGE_TOOLS
            || ui->screen == PSP_UI_SCREEN_PAGE_INFORMATION
            || ui->screen == PSP_UI_SCREEN_SITE_CONTROLS;
        TilefinchSiteSummary policy = tilefinch_view_site_summary(page, view.url, show_details);
        if (show_details) {
        ui->site_cookie_count = policy.cookie_count > UINT16_MAX
            ? UINT16_MAX : (uint16_t)policy.cookie_count;
        ui->site_storage_count = policy.storage_count > UINT16_MAX
            ? UINT16_MAX : (uint16_t)policy.storage_count;
        ui->site_data_bytes = policy.data_bytes > UINT32_MAX
            ? UINT32_MAX : (uint32_t)policy.data_bytes;
        ui->site_tls_verify_result = (int32_t) view.tls_verify_result;
        ui->site_tls_verify_result_available =
            view.tls_verify_result_available;
        snprintf(ui->site_tls_version, sizeof(ui->site_tls_version), "%s",
                 view.tls_version[0] == '\0'
                    ? (view.secure ? "TLS" : "HTTP")
                    : view.tls_version);
        /* The issuer is the server's own text; only our placeholder for
           its absence is translated. */
        snprintf(ui->site_tls_issuer, sizeof(ui->site_tls_issuer), "%s",
                 view.tls_peer_issuer[0] == '\0'
                    ? tilefinch_ui_text(view.secure
                          ? "Certificate issuer unavailable"
                          : "No TLS certificate")
                    : view.tls_peer_issuer);
        }
        if (psp_ui_internal_url(view.url))
            ui->page_requests_blocked = 0;
        /* Per-site policy is shown only on the menu screens (site controls,
           options). Each lookup derives the URL's site key, so skip them on
           the page and HOME frames that run every vblank; a menu frame
           refreshes them after the screen switch, before it presents. */
        ui->feed_count = 0;
        ui->feed_original = 0;
        if (ui->screen == PSP_UI_SCREEN_PAGE
            || ui->screen == PSP_UI_SCREEN_HOME) goto site_policy_done;
        ui->image_site = tilefinch_settings_image_override(profile, view.url);
        ui->feed_site = (unsigned)tilefinch_settings_feed_override(profile, view.url);
        if (!view.loading && !ui->captive_portal_active
            && (ui->screen == PSP_UI_SCREEN_PAGE_TOOLS
                || ui->screen == PSP_UI_SCREEN_FAILURE_RECOVERY)) {
            ui->feed_original = tilefinch_view_feed_source(page, NULL, 0);
            if (ui->screen == PSP_UI_SCREEN_PAGE_TOOLS) {
                if (ui->page_tools && ui->page_tools->feeds)
                    ui->feed_count = (unsigned)ui->page_tools->feeds->count;
            } else if (tilefinch_settings_feed_mode(profile, view.url) != FEED_OFF) {
                ui->feed_count = tilefinch_view_feed_count(page);
            }
        }
        ui->site_javascript_enabled =
            tilefinch_settings_site_javascript_enabled(profile, view.url);
        ui->mixed_content_site_allowed = policy.mixed_content;
        ui->insecure_audio_site_answer = (unsigned) policy.insecure_audio;
        ui->microphone_site_answer = (uint8_t)
            tilefinch_settings_microphone_site(profile, view.url);
        ui->third_party_cookie_site_allowed =
            tilefinch_settings_third_party_cookie_site_allowed(
                profile, view.url);
        ui->reader_site_always =
            tilefinch_settings_reader_site_always(profile, view.url);
        psp_app_site_storage_sync_ui(
            ui, policy.storage_tier, profile, view.url);
        ui->content_blocker_mode = (uint8_t) (policy.blocker_available
            ? policy.blocker_mode
            : tilefinch_settings_content_blocker_mode(profile));
        ui->content_blocker_cosmetic_hiding =
            tilefinch_settings_content_blocker_cosmetic_hiding(profile);
        ui->content_blocker_paywall_scripts =
            tilefinch_settings_content_blocker_paywall_scripts(profile);
        ui->cookie_banner_hidden =
            tilefinch_settings_cookie_banner_hidden(profile, view.url);
        uint64_t total_blocked =
            tilefinch_settings_content_blocker_total_blocked(profile);
        ui->total_requests_blocked = total_blocked > UINT32_MAX
            ? UINT32_MAX : (uint32_t) total_blocked;
        bool allowlist_applied = !policy.blocker_available
            || policy.allowed_sites
                   == tilefinch_settings_content_blocker_allowed_site_count(
                          profile);
        ui->content_blocker_site_allowed =
            ui->content_blocker_mode != CONTENT_BLOCKER_OFF
            && allowlist_applied
            && tilefinch_settings_content_blocker_site_allowed(
                   profile, view.url);
    }
site_policy_done:;
    TilefinchCursor cursor = info.cursor;
    PspUiCursorShape shape = PSP_UI_CURSOR_CROSSHAIR;
    switch (cursor) {
        case TILEFINCH_CURSOR_POINTER:
            shape = PSP_UI_CURSOR_POINTER;
            break;
        case TILEFINCH_CURSOR_TEXT:
            shape = PSP_UI_CURSOR_TEXT;
            break;
        case TILEFINCH_CURSOR_MOVE:
            shape = PSP_UI_CURSOR_MOVE;
            break;
        case TILEFINCH_CURSOR_WAIT:
            shape = PSP_UI_CURSOR_WAIT;
            break;
        case TILEFINCH_CURSOR_NOT_ALLOWED:
            shape = PSP_UI_CURSOR_NOT_ALLOWED;
            break;
        case TILEFINCH_CURSOR_HORIZONTAL:
            shape = PSP_UI_CURSOR_RESIZE_HORIZONTAL;
            break;
        case TILEFINCH_CURSOR_VERTICAL:
            shape = PSP_UI_CURSOR_RESIZE_VERTICAL;
            break;
        case TILEFINCH_CURSOR_HIDDEN:
            shape = PSP_UI_CURSOR_HIDDEN;
            break;
        case TILEFINCH_CURSOR_AUTO:
        case TILEFINCH_CURSOR_CROSSHAIR:
        default:
            break;
    }
    psp_ui_set_page_interaction(
        ui, shape, info.scrollbar_width);
    psp_ui_set_focus(
        ui, view.has_focus && !view.focus_has_authored_outline,
        view.focus_x, view.focus_y,
        view.focus_width, view.focus_height);
    TilefinchField text_info;
    ui->focus_editable = view.has_focus
        && tilefinch_view_field(page, TILEFINCH_FIELD_CURRENT, &text_info)
        && !text_info.multiline;
}

/* Captures the visible frame and starts the bounded PNG writer. */
__attribute__((noinline))
void psp_app_take_screenshot(
    PspApp *app, const uint16_t *engine_frame)
{
    Budget *budget = app->browser->budget;
    if (app->interactive->screenshot.writer.status
            == SCREENSHOT_PNG_PENDING) {
        psp_ui_show_status(
            &app->process->presentation.ui, "SCREENSHOT ALREADY SAVING", 180);
        return;
    }
    char destination[SCREENSHOT_PNG_PATH_CAPACITY] = {0};
    PspScreenshotDestination destination_status =
        psp_screenshot_destination(
            app->process->install_paths.data_dir, destination);
    if (destination_status
            == PSP_SCREENSHOT_DESTINATION_FULL) {
        psp_ui_show_status(
            &app->process->presentation.ui,
            "MEMORY STICK FULL - SCREENSHOT NOT SAVED",
            240);
        return;
    }
    if (destination_status
            != PSP_SCREENSHOT_DESTINATION_OK) {
        psp_ui_show_status(
            &app->process->presentation.ui, "SCREENSHOT FOLDER UNAVAILABLE", 240);
        return;
    }
    /* Under a loading scope the supervisor presents too: fence it out from
       this present until its picture has been copied. */
    bool fenced = psp_presentation_fence_acquire();
    if (!psp_present_internal(engine_frame, &app->process->presentation.ui, true)) {
        psp_presentation_fence_release(fenced);
        psp_ui_show_status(
            &app->process->presentation.ui, "SCREENSHOT VIEW UNAVAILABLE", 240);
        return;
    }
    const uint16_t *visible =
        psp_display_front_buffer(&psp_display);
    size_t screenshot_pixel_count =
        (size_t) PSP_SCREEN_WIDTH * PSP_SCREEN_HEIGHT;
    app->interactive->screenshot.pixels = budget_malloc_category(
        budget, BUDGET_CATEGORY_RENDER,
        screenshot_pixel_count * sizeof(*app->interactive->screenshot.pixels));
    if (visible == NULL || app->interactive->screenshot.pixels == NULL) {
        psp_presentation_fence_release(fenced);
        budget_free(budget, app->interactive->screenshot.pixels);
        app->interactive->screenshot.pixels = NULL;
        psp_ui_show_status(
            &app->process->presentation.ui, "NOT ENOUGH MEMORY FOR SCREENSHOT", 240);
        return;
    }
    for (int y = 0; y < PSP_SCREEN_HEIGHT; y++) {
        memcpy(
            app->interactive->screenshot.pixels
                + (size_t) y * PSP_SCREEN_WIDTH,
            visible + (size_t) y * PSP_VRAM_STRIDE,
            PSP_SCREEN_WIDTH * sizeof(*app->interactive->screenshot.pixels));
    }
    psp_presentation_fence_release(fenced);
    if (!screenshot_png_begin(
            &app->interactive->screenshot.writer, destination,
            app->interactive->screenshot.pixels, PSP_SCREEN_WIDTH,
            PSP_SCREEN_HEIGHT, PSP_SCREEN_WIDTH)) {
        printf(
            "tilefinch-screenshot: event=begin-failed "
            "error=\"%s\"\n",
            screenshot_png_error(&app->interactive->screenshot.writer));
        screenshot_png_cancel(&app->interactive->screenshot.writer);
        budget_free(budget, app->interactive->screenshot.pixels);
        app->interactive->screenshot.pixels = NULL;
        psp_ui_show_status(
            &app->process->presentation.ui, "SCREENSHOT COULD NOT START", 240);
        return;
    }
    app->interactive->screenshot.reported_tenth = 0;
    psp_ui_show_status(
        &app->process->presentation.ui, "SAVING SCREENSHOT 0%", 240);
    printf(
        "tilefinch-screenshot: event=start path=\"%s\" "
        "bytes=%zu\n",
        destination,
        screenshot_pixel_count
            * sizeof(*app->interactive->screenshot.pixels));
}
