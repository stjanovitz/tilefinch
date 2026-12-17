/*
 * Regression coverage for the scanout front end.
 *
 * The defect these tests exist for: the browser published frames with an
 * immediate-mode flag the display service rejects, ignored the error, and
 * counted the present as successful.  The panel stayed blank for every run
 * while validation reported healthy presentation counters.  The tests below
 * pin the flag, the mode call, the null-alias guard, and — above all — that a
 * refused present is visible as a failure rather than absorbed.
 */

#include "tilefinch/psp_display.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/psp_input_cadence.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return false; \
    } \
} while (0)

typedef struct {
    uint16_t *memory;
    int set_mode_calls;
    int mode_result;
    int mode_width;
    int mode_height;
    int present_calls;
    int present_result;
    int vblank_waits;
    int flush_calls;
    void *last_flush_address;
    size_t last_flush_bytes;
    bool flush_after_present;
    void *last_address;
    int last_stride;
    int last_format;
    int last_sync;
    unsigned event_sequence;
    unsigned flush_event;
    unsigned present_event;
    unsigned vblank_event;
} FakeDisplay;

static FakeDisplay fake;
static PspDisplay *serviced_display;
static unsigned serviced_back, service_calls;
static bool service_fence_valid;

static void fake_service(void *context)
{
    service_calls++;
    service_fence_valid = service_fence_valid
        && context == serviced_display
        && serviced_display->back_buffer == serviced_back
        && fake.present_event > fake.flush_event
        && fake.last_sync == PSP_DISPLAY_SYNC_NEXT_FRAME;
}

static void *fake_compose_base(void)
{
    return fake.memory;
}

static void fake_flush_range(void *address, size_t bytes)
{
    fake.flush_calls++;
    fake.flush_event = ++fake.event_sequence;
    fake.last_flush_address = address;
    fake.last_flush_bytes = bytes;
    /* Scanout must never be handed a buffer that was not written back. */
    if (fake.flush_calls <= fake.present_calls) fake.flush_after_present = true;
}

static int fake_set_mode(int mode, int width, int height)
{
    (void) mode;
    fake.set_mode_calls++;
    fake.mode_width = width;
    fake.mode_height = height;
    return fake.mode_result;
}

static int fake_set_frame_buffer(void *address, int stride, int format,
                                 int sync)
{
    fake.present_calls++;
    fake.present_event = ++fake.event_sequence;
    fake.last_address = address;
    fake.last_stride = stride;
    fake.last_format = format;
    fake.last_sync = sync;
    return fake.present_result;
}

static void fake_wait_vblank(void)
{
    fake.vblank_waits++;
    fake.vblank_event = ++fake.event_sequence;
}

static const PspDisplayBackend fake_backend = {
    .compose_base = fake_compose_base,
    .flush_range = fake_flush_range,
    .set_mode = fake_set_mode,
    .set_frame_buffer = fake_set_frame_buffer,
    .wait_vblank = fake_wait_vblank
};

static void fake_wait_serviced(void *buffer, int stride, int format,
    PspDisplayWaitService service, void *context)
{
    service_fence_valid = service_fence_valid
        && buffer == fake.last_address && stride == fake.last_stride
        && format == fake.last_format;
    for (unsigned at = 0; at < 8u; at++) service(context);
    fake_wait_vblank();
}

static bool fake_reset(void)
{
    free(fake.memory);
    memset(&fake, 0, sizeof(fake));
    /* The whole EDRAM plan, not just the two page buffers: the video surface
       and the overlay scratch live above them at fixed offsets. */
    fake.memory = calloc(
        PSP_DISPLAY_EDRAM_BYTES / sizeof(*fake.memory),
        sizeof(*fake.memory));
    return fake.memory != NULL;
}

static uint32_t expected_widen(uint16_t pixel)
{
    unsigned red = tilefinch_rgb565_red_code(pixel);
    unsigned green = (unsigned) (pixel >> 5) & 63u;
    unsigned blue = tilefinch_rgb565_blue_code(pixel);
    red = (red << 3) | (red >> 2);
    green = (green << 2) | (green >> 4);
    blue = (blue << 3) | (blue >> 2);
    return (uint32_t) red | ((uint32_t) green << 8)
        | ((uint32_t) blue << 16) | UINT32_C(0xff000000);
}

/* The browser was blank because it published with the immediate-mode flag.
   Pin the sync mode, the format, the stride, and the mode call. */
static bool test_publish_uses_next_frame_and_claims_the_mode(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));

    CHECK(fake.set_mode_calls == 1);
    CHECK(fake.mode_width == PSP_DISPLAY_SCREEN_WIDTH);
    CHECK(fake.mode_height == PSP_DISPLAY_SCREEN_HEIGHT);

    CHECK(psp_display_publish(&display));
    CHECK(fake.last_sync == PSP_DISPLAY_SYNC_NEXT_FRAME);
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGB565);
    CHECK(fake.last_stride == PSP_DISPLAY_STRIDE);
    /* A frame must be complete before it is queued, and the old front must
       not become reusable until the requested next-vblank latch occurs. */
    CHECK(fake.flush_event < fake.present_event);
    CHECK(fake.present_event < fake.vblank_event);
    CHECK(psp_display_healthy(&display));
    return true;
}

/* The defect that hid everything else: a refused present reported success. */
static bool test_serviced_publication_keeps_rotation_behind_the_latch(void)
{
    CHECK(fake_reset());
    PspDisplayBackend backend = fake_backend;
    backend.wait_vblank_serviced = fake_wait_serviced;
    PspDisplay display;
    CHECK(psp_display_begin(&display, &backend));
    serviced_display = &display;
    for (unsigned video = 0; video < 2u; video++) {
        if (video) CHECK(psp_display_video_begin(&display));
        service_calls = 0;
        service_fence_valid = true;
        serviced_back = display.back_buffer;
        CHECK(psp_display_publish_serviced(&display, fake_service, &display));
        CHECK(service_calls == 8u && service_fence_valid);
        CHECK(display.back_buffer != serviced_back);
        serviced_back = display.back_buffer;
        service_calls = 0;
        fake.present_result = -5;
        CHECK(!psp_display_publish_serviced(&display, fake_service, &display));
        CHECK(service_calls == 0 && display.back_buffer == serviced_back);
        fake.present_result = 0;
        CHECK(psp_display_publish_serviced(&display, NULL, NULL));
        CHECK(service_calls == 0);
        backend.wait_vblank_serviced = NULL;
        CHECK(psp_display_publish_serviced(&display, fake_service, &display));
        CHECK(service_calls == 0); /* optional seam: ordinary wait remains */
        backend.wait_vblank_serviced = fake_wait_serviced;
    }
    return true;
}

static bool test_rejected_present_is_a_failure_not_a_frame(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));

    fake.present_result = -1;
    CHECK(!psp_display_publish(&display));
    CHECK(!psp_display_healthy(&display));
    CHECK(display.rejections == 1);
    CHECK(display.presents == 1);
    CHECK(display.first_error == -1);
    /* A refused request has no latch to wait for. */
    CHECK(fake.vblank_waits == 0);

    /* The panel never changed, so the buffer just composed is still the one
       being scanned out; rotating would hand the caller a live surface. */
    uint16_t *back = psp_display_back_buffer(&display);
    fake.present_result = -2;
    CHECK(!psp_display_publish(&display));
    CHECK(psp_display_back_buffer(&display) == back);
    CHECK(display.rejections == 2);
    /* The first error is the diagnostic one and must not be overwritten. */
    CHECK(display.first_error == -1);
    return true;
}

static bool test_buffers_rotate_and_stay_distinct(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));

    uint16_t *first_back = psp_display_back_buffer(&display);
    uint16_t *first_front = psp_display_front_buffer(&display);
    CHECK(first_back != NULL && first_front != NULL);
    CHECK(first_back != first_front);
    /* Page mode owns three stride-pages inside the EDRAM allocation. */
    CHECK(first_front == first_back
              + 2u * PSP_DISPLAY_BUFFER_PIXELS);

    CHECK(psp_display_publish(&display));
    CHECK(fake.last_address == first_back);
    uint16_t *second_back = psp_display_back_buffer(&display);
    CHECK(second_back == first_back + PSP_DISPLAY_BUFFER_PIXELS);
    CHECK(psp_display_front_buffer(&display) == first_back);

    CHECK(psp_display_publish(&display));
    CHECK(fake.last_address == second_back);
    CHECK(psp_display_back_buffer(&display) == first_front);
    CHECK(psp_display_front_buffer(&display) == second_back);
    CHECK(psp_display_publish(&display));
    CHECK(fake.last_address == first_front);
    CHECK(psp_display_back_buffer(&display) == first_back);
    CHECK(psp_display_front_buffer(&display) == first_front);
    CHECK(display.presents == 3 && display.rejections == 0);
    return true;
}

/* A refused mode must be observable rather than assumed to have worked. */
static bool test_refused_mode_is_reported(void)
{
    CHECK(fake_reset());
    fake.mode_result = -3;
    PspDisplay display;
    CHECK(!psp_display_begin(&display, &fake_backend));
    CHECK(display.mode_error == -3);
    CHECK(!psp_display_healthy(&display));
    return true;
}

static bool test_unusable_backend_is_refused(void)
{
    PspDisplay display;
    CHECK(!psp_display_begin(&display, NULL));
    CHECK(!psp_display_publish(&display));
    CHECK(psp_display_back_buffer(&display) == NULL);

    /* A partially populated backend must not be trusted either. */
    PspDisplayBackend partial = fake_backend;
    partial.set_frame_buffer = NULL;
    CHECK(!psp_display_begin(&display, &partial));
    CHECK(!psp_display_healthy(&display));
    return true;
}

/*
 * The CPU composes through the cached alias, so the buffer must be written
 * back before scanout is pointed at it. Composing through the uncached alias
 * instead skips the writeback but costs the cache for a quarter megabyte of
 * stores every frame, which is visible as input lag on the device.
 */
static bool test_publish_writes_back_before_scanout(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));

    uint16_t *back = psp_display_back_buffer(&display);
    CHECK(psp_display_publish(&display));
    CHECK(fake.flush_calls == 1);
    CHECK(fake.last_flush_address == back);
    /* The whole stride-padded buffer, not just the visible width. */
    CHECK(fake.last_flush_bytes
          == PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t));
    CHECK(!fake.flush_after_present);

    /* Each buffer is written back as it is published, not only the first. */
    CHECK(psp_display_publish(&display));
    CHECK(fake.flush_calls == 2);
    CHECK(fake.last_flush_address == psp_display_front_buffer(&display));
    CHECK(!fake.flush_after_present);
    return true;
}

static bool test_rearm_reasserts_last_front_without_rotation(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    uint16_t *first_back = psp_display_back_buffer(&display);
    CHECK(psp_display_publish(&display));
    uint16_t *front = psp_display_front_buffer(&display);
    unsigned back_after_publish = display.back_buffer;
    CHECK(front == first_back);

    CHECK(psp_display_rearm(&display));
    CHECK(display.rearms == 1);
    CHECK(display.rearm_failures == 0);
    CHECK(display.last_rearm_error == 0);
    CHECK(display.back_buffer == back_after_publish);
    CHECK(fake.set_mode_calls == 2);
    CHECK(fake.present_calls == 2);
    CHECK(fake.last_address == front);
    CHECK(fake.last_stride == PSP_DISPLAY_STRIDE);
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGB565);
    CHECK(fake.last_sync == PSP_DISPLAY_SYNC_NEXT_FRAME);
    CHECK(fake.flush_calls == 2);
    CHECK(fake.last_flush_address == front);
    CHECK(fake.vblank_waits == 2);
    return true;
}

static bool test_rearm_failure_is_observable(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    CHECK(psp_display_publish(&display));
    unsigned back_after_publish = display.back_buffer;
    fake.present_result = -77;

    CHECK(!psp_display_rearm(&display));
    CHECK(display.rearms == 1);
    CHECK(display.rearm_failures == 1);
    CHECK(display.last_rearm_error == -77);
    CHECK(display.back_buffer == back_after_publish);
    CHECK(display.presents == 1);
    CHECK(display.rejections == 0);
    CHECK(!psp_display_healthy(&display));
    return true;
}

/*
 * The fullscreen-video scanout format.
 *
 * Video is the one surface whose bytes must reach the panel unconverted, so
 * scanout runs in 8888 while a decoded frame owns the screen. Two things can
 * go badly wrong and neither is visible from inside a single present: a
 * 16-bit composer writing while the panel is latched on the 32-bit surface,
 * which is the whole screen turned to noise, and a surface that overlaps
 * another and silently corrupts it. Pin the format, the byte counts, the
 * layout, and the mutual exclusion of the two sets of accessors.
 */
static bool test_video_surface_switches_format_and_buffers(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    CHECK(!psp_display_video_active(&display));
    CHECK(psp_display_video_back_buffer(&display) == NULL);
    CHECK(psp_display_video_overlay_scratch(&display) == NULL);
    uint16_t *page_back = psp_display_back_buffer(&display);
    CHECK(page_back != NULL);
    for (size_t at = 0; at < PSP_DISPLAY_BUFFER_PIXELS; at++)
        page_back[at] = (uint16_t) (at * 73u + 0x1234u);
    CHECK(psp_display_publish(&display));
    CHECK(psp_display_front_buffer(&display) != NULL);
    int presents_before = fake.present_calls;
    uint32_t content_epoch_before = psp_display_edram_content_epoch();

    /* Entering latches one 8888 bridge frame whose pixels exactly reproduce
       the complete 565 loading UI. The decoded frame is not admitted until
       this format transition has reached a vertical boundary. */
    CHECK(psp_display_video_begin(&display));
    CHECK(psp_display_edram_content_epoch() != content_epoch_before);
    uint32_t video_content_epoch = psp_display_edram_content_epoch();
    CHECK(psp_display_video_begin(&display));
    CHECK(psp_display_edram_content_epoch() == video_content_epoch);
    CHECK(psp_display_video_active(&display));
    CHECK(fake.present_calls == presents_before + 1);
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGBA8888);
    CHECK(fake.last_address == psp_display_video_front_buffer(&display));
    const uint32_t *bridge = psp_display_video_front_buffer(&display);
    CHECK(bridge != NULL);
    for (size_t at = 0; at < PSP_DISPLAY_BUFFER_PIXELS; at++)
        CHECK(bridge[at] == expected_widen(page_back[at]));
    CHECK(display.surface_entries == 1);
    /* And the 16-bit accessors refuse, so a composer that forgot to leave
       fails loudly instead of writing 565 rows into a 32-bit buffer. */
    CHECK(psp_display_back_buffer(&display) == NULL);
    CHECK(psp_display_front_buffer(&display) == NULL);

    uint32_t *video_back = psp_display_video_back_buffer(&display);
    uint32_t *video_front = psp_display_video_front_buffer(&display);
    uint32_t *texture = psp_display_video_texture(&display);
    uint16_t *scratch = psp_display_video_overlay_scratch(&display);
    CHECK(video_back != NULL && video_front != NULL);
    CHECK(texture != NULL && scratch != NULL);
    CHECK(video_back != video_front);
    /*
     * The video layout: two 32-bit buffers at the base, the staged texture
     * above them, the scratch above that, all inside 2 MiB. The texture is in
     * EDRAM because the device measured the engine's read of a main-memory
     * one at 10,312us against 456us to write the frame.
     */
    unsigned char *base = (unsigned char *) fake.memory;
    unsigned char *slot0 = base + PSP_DISPLAY_VIDEO_BASE_BYTES;
    unsigned char *slot1 = slot0 + PSP_DISPLAY_VIDEO_BUFFER_BYTES;
    /* Which of the pair is back and which is front follows the rotation; both
       slots are the two the layout names. */
    CHECK(((unsigned char *) video_back == slot0
           && (unsigned char *) video_front == slot1)
          || ((unsigned char *) video_back == slot1
              && (unsigned char *) video_front == slot0));
    CHECK((unsigned char *) texture
              == base + PSP_DISPLAY_VIDEO_TEXTURE_BASE_BYTES);
    CHECK((unsigned char *) scratch
              == base + PSP_DISPLAY_OVERLAY_BASE_BYTES);
    CHECK(PSP_DISPLAY_OVERLAY_BASE_BYTES
              + PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t)
          <= PSP_DISPLAY_EDRAM_BYTES);
    /* The four video-mode regions must not overlap each other, whatever the
       arithmetic above is edited to. */
    CHECK((unsigned char *) texture
          >= slot1 + PSP_DISPLAY_VIDEO_BUFFER_BYTES);
    CHECK((unsigned char *) scratch
          >= (unsigned char *) texture + PSP_DISPLAY_VIDEO_TEXTURE_BYTES);
    /* It holds the shipping texture: 512 columns of a 272-row surface. */
    CHECK(PSP_DISPLAY_VIDEO_TEXTURE_BYTES >= (size_t) 512 * 272 * 4);
    /* And it deliberately lies over the page buffers, which is what pays for
       it -- so entering video mode must be understood to destroy them. */
    CHECK(PSP_DISPLAY_VIDEO_BASE_BYTES == 0);

    /* Write the video buffers so the page buffers underneath them are
       genuinely destroyed; a clear that is only trivially true proves
       nothing. */
    for (size_t at = 0; at < PSP_DISPLAY_VIDEO_BUFFER_PIXELS; at++) {
        video_back[at] = UINT32_C(0xdeadbeef);
        video_front[at] = UINT32_C(0xdeadbeef);
    }
    CHECK(psp_display_publish(&display));
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGBA8888);
    CHECK(fake.last_stride == PSP_DISPLAY_STRIDE);
    CHECK(fake.last_sync == PSP_DISPLAY_SYNC_NEXT_FRAME);
    CHECK(fake.last_address == video_back);
    /* Four bytes a pixel, or scanout reads half the frame stale. */
    CHECK(fake.last_flush_address == video_back);
    CHECK(fake.last_flush_bytes
          == PSP_DISPLAY_VIDEO_BUFFER_PIXELS * sizeof(uint32_t));
    CHECK(!fake.flush_after_present);
    CHECK(psp_display_video_back_buffer(&display) == video_front);

    /* Leaving cannot wait for the next publish: it reasserts the last 16-bit
       front buffer immediately, because what runs next writes that address. */
    int presents_before_exit = fake.present_calls;
    CHECK(psp_display_video_end(&display));
    CHECK(!psp_display_video_active(&display));
    CHECK(fake.present_calls == presents_before_exit + 1);
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGB565);
    CHECK(fake.last_flush_bytes
          == PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t));
    CHECK(display.surface_exits == 1);
    /* Both surfaces share one rotation, so which 16-bit buffer is reasserted
       follows the video presents left behind. It must be one of the three
       page slots, and the address handed to scanout must be the one the
       accessors now describe. */
    uint16_t *restored = psp_display_front_buffer(&display);
    CHECK(restored != NULL && fake.last_address == restored);
    CHECK(restored >= fake.memory
          && restored < fake.memory
              + PSP_DISPLAY_PAGE_BUFFER_COUNT
                    * PSP_DISPLAY_BUFFER_PIXELS);
    CHECK(((size_t) (restored - fake.memory)
              % PSP_DISPLAY_BUFFER_PIXELS) == 0u);
    CHECK(restored != psp_display_back_buffer(&display));
    /*
     * The video layout was written over the page buffers, so what is being
     * reasserted holds video bytes. It must be cleared first: one frame of
     * black while the next present composes the page, not one frame of a
     * 32-bit picture read as 565.
     */
    for (size_t at = 0; at < PSP_DISPLAY_BUFFER_PIXELS; at++)
        CHECK(restored[at] == 0);

    /* Idempotent, which is what lets every exit path assert it blindly. */
    presents_before_exit = fake.present_calls;
    CHECK(psp_display_video_end(&display));
    CHECK(fake.present_calls == presents_before_exit);
    CHECK(display.surface_exits == 1);
    CHECK(psp_display_healthy(&display));
    return true;
}

/* The video pair overlays the page triple. For every possible page rotation,
   the first 32-bit compose must use storage disjoint from the 16-bit front
   the panel is still scanning. The old modulo mapping failed specifically at
   page back 2/front 1: video slot 0 overwrote that visible page buffer before
   the format switch, producing two frames of coloured noise on hardware. */
static bool test_video_entry_avoids_visible_page_buffer(void)
{
    for (unsigned page_back = 0; page_back < 3u; page_back++) {
        CHECK(fake_reset());
        PspDisplay display;
        CHECK(psp_display_begin(&display, &fake_backend));
        display.back_buffer = page_back;
        unsigned page_front = (page_back + 2u) % 3u;
        unsigned char *page_start = (unsigned char *) fake.memory
            + (size_t) page_front * PSP_DISPLAY_BUFFER_PIXELS
                * sizeof(uint16_t);
        unsigned char *page_end = page_start
            + PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t);

        unsigned expected_video = page_front == 2u ? 0u : 1u;
        unsigned char *bridge_start = (unsigned char *) fake.memory
            + (size_t) expected_video * PSP_DISPLAY_VIDEO_BUFFER_BYTES;
        unsigned char *bridge_end = bridge_start
            + PSP_DISPLAY_VIDEO_BUFFER_BYTES;
        CHECK(bridge_end <= page_start || page_end <= bridge_start);
        /* Exhaust all 565 values, neighboring colors, repeated pairs and
           padding. Even a first pair of zero must be opaque black. */
        uint16_t *front = (uint16_t *)page_start;
        for (size_t i = 0; i < PSP_DISPLAY_BUFFER_PIXELS; i++) {
            uint16_t p = i < 2 ? 0 : i < 65538 ? (uint16_t)(i - 2)
                : (i & 1u) ? 0x07e0 : 0xf81f;
            front[i] = tilefinch_rgb565_pack_codes(p >> 11, (p >> 5) & 63, p & 31);
        }

        CHECK(psp_display_video_begin(&display));
        CHECK(fake.last_address == bridge_start);
        for (size_t i = 0; i < PSP_DISPLAY_BUFFER_PIXELS; i++) {
            uint16_t p = i < 2 ? 0 : i < 65538 ? (uint16_t)(i - 2)
                : (i & 1u) ? 0x07e0 : 0xf81f;
            unsigned r = p >> 11, g = (p >> 5) & 63, b = p & 31;
            uint32_t expected = UINT32_C(0xff000000) | (r * 8 + r / 4)
                | ((g * 4 + g / 16) << 8) | ((b * 8 + b / 4) << 16);
            CHECK(((uint32_t *)bridge_start)[i] == expected);
        }
        CHECK(display.back_buffer == (expected_video ^ 1u));
        unsigned char *video_start = (unsigned char *)
            psp_display_video_back_buffer(&display);

        CHECK(psp_display_publish(&display));
        CHECK(fake.last_address == video_start);
        CHECK(psp_display_video_end(&display));
        unsigned decoded_video = expected_video ^ 1u;
        unsigned restored_page = decoded_video == 0u ? 2u : 0u;
        unsigned char *restored_start = (unsigned char *) fake.memory
            + (size_t) restored_page * PSP_DISPLAY_BUFFER_PIXELS
                * sizeof(uint16_t);
        unsigned char *restored_end = restored_start
            + PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t);
        unsigned char *video_end = video_start + PSP_DISPLAY_VIDEO_BUFFER_BYTES;
        /* The cleared 16-bit page buffer must be disjoint from the live
           scanned-out 32-bit video buffer so memset never tears it. */
        CHECK(restored_end <= video_start || video_end <= restored_start);
        CHECK(fake.last_address == restored_start);
        CHECK(psp_display_front_buffer(&display) == (uint16_t *) restored_start);
    }
    return true;
}

/* A display service that refuses the 16-bit reassert must not leave the
   process believing it is back on the page's surface without saying so. */
static bool test_video_surface_exit_failure_is_observable(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    CHECK(psp_display_publish(&display));
    CHECK(psp_display_video_begin(&display));
    fake.present_result = -9;
    CHECK(!psp_display_video_end(&display));
    CHECK(display.surface_failures == 1);
    CHECK(display.last_surface_error == -9);
    CHECK(!psp_display_healthy(&display));
    /* The accessors still follow the surface field, so the caller composes
       into the buffer scanout will be pointed at on the next publish. */
    CHECK(!psp_display_video_active(&display));
    CHECK(psp_display_back_buffer(&display) != NULL);
    return true;
}

/* Resume reasserts whatever surface is current, in its own format. */
static bool test_rearm_follows_the_active_surface(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    CHECK(psp_display_video_begin(&display));
    CHECK(psp_display_publish(&display));
    uint32_t *front = psp_display_video_front_buffer(&display);
    CHECK(psp_display_rearm(&display));
    CHECK(fake.last_format == PSP_DISPLAY_FORMAT_RGBA8888);
    CHECK(fake.last_address == front);
    CHECK(fake.last_flush_bytes
          == PSP_DISPLAY_VIDEO_BUFFER_PIXELS * sizeof(uint32_t));
    return true;
}

static bool test_cursor_cadence_excludes_idle_but_not_slow_motion(void)
{
    PspInputCadence cadence = {0};
    psp_input_cadence_observe(&cadence, true, 0);
    psp_input_cadence_observe(&cadence, true, 16000);
    psp_input_cadence_observe(&cadence, false, 32000);
    psp_input_cadence_observe(&cadence, false, 48000);
    psp_input_cadence_observe(&cadence, true, 1000000);
    psp_input_cadence_observe(&cadence, true, 1016000);
    CHECK(cadence.intervals == 2 && cadence.segments == 2);
    CHECK(cadence.total_us == 32000 && cadence.max_us == 16000);
    /* A real stall during continued motion must still fail a cadence gate. */
    psp_input_cadence_observe(&cadence, true, 1116000);
    CHECK(cadence.intervals == 3 && cadence.max_us == 100000);
    return true;
}

static bool test_row_copy_preserves_pixels_padding_and_display_state(void)
{
    static _Alignas(16) uint16_t frame[
        PSP_DISPLAY_SCREEN_WIDTH * PSP_DISPLAY_SCREEN_HEIGHT + 8u];
    static const unsigned bands[][2] = {
        {0u, PSP_DISPLAY_SCREEN_HEIGHT}, {19u, 251u}, {0u, 1u},
        {PSP_DISPLAY_SCREEN_HEIGHT - 1u, PSP_DISPLAY_SCREEN_HEIGHT},
        {0u, 0u}, {PSP_DISPLAY_SCREEN_HEIGHT, PSP_DISPLAY_SCREEN_HEIGHT}
    };
    for (size_t i = 0; i < sizeof(frame) / sizeof(frame[0]); i++)
        frame[i] = (uint16_t) (i * 197u ^ i >> 7u);
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    for (unsigned source_offset = 0; source_offset < 2u; source_offset++) {
        for (unsigned destination_offset = 0; destination_offset < 2u;
             destination_offset++) {
            display.base = fake.memory + destination_offset;
            for (unsigned eligible = 0; eligible < 2u; eligible++) {
                for (size_t b = 0; b < sizeof(bands) / sizeof(bands[0]); b++) {
                    memset(fake.memory, 0xa5, PSP_DISPLAY_EDRAM_BYTES);
                    uint16_t *back = psp_display_back_buffer(&display);
                    const uint16_t *source = frame + source_offset;
                    CHECK(psp_display_copy_rgb565_rows(
                        &display, source, bands[b][0], bands[b][1],
                        eligible != 0u) == PSP_DISPLAY_ROW_COPY_MEMCPY);
                    for (unsigned y = 0; y < PSP_DISPLAY_SCREEN_HEIGHT; y++) {
                        for (unsigned x = 0; x < PSP_DISPLAY_STRIDE; x++) {
                            bool copied = y >= bands[b][0] && y < bands[b][1]
                                && x < PSP_DISPLAY_SCREEN_WIDTH;
                            uint16_t expected = copied
                                ? source[(size_t) y * PSP_DISPLAY_SCREEN_WIDTH + x]
                                : UINT16_C(0xa5a5);
                            CHECK(back[(size_t) y * PSP_DISPLAY_STRIDE + x]
                                  == expected);
                        }
                    }
                    if (destination_offset != 0u)
                        CHECK(fake.memory[0] == UINT16_C(0xa5a5));
                    CHECK(back[PSP_DISPLAY_BUFFER_PIXELS] == UINT16_C(0xa5a5));
                    CHECK(psp_display_back_buffer(&display) == back);
                    CHECK(display.presents == 0u && display.back_buffer == 0u);
                    CHECK(fake.flush_calls == 0 && fake.present_calls == 0
                          && fake.vblank_waits == 0);
                }
            }
        }
    }
    return true;
}

static bool test_row_copy_refuses_invalid_or_overlapping_bands(void)
{
    static uint16_t frame[PSP_DISPLAY_SCREEN_WIDTH * PSP_DISPLAY_SCREEN_HEIGHT];
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    memset(fake.memory, 0xa5, PSP_DISPLAY_EDRAM_BYTES);
    CHECK(psp_display_copy_rgb565_rows(NULL, frame, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, NULL, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, frame, 2, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, frame, 0,
        PSP_DISPLAY_SCREEN_HEIGHT + 1u, true) == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, frame, UINT32_MAX,
        UINT32_MAX, true) == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, fake.memory, 0, 1, false)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_rgb565_rows(&display, fake.memory + 8u, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    display.base = fake.memory + 8u;
    CHECK(psp_display_copy_rgb565_rows(&display, fake.memory, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    display.surface = PSP_DISPLAY_SURFACE_RGBA8888;
    CHECK(psp_display_copy_rgb565_rows(&display, frame, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    display.surface = PSP_DISPLAY_SURFACE_RGB565;
    display.base = NULL;
    CHECK(psp_display_copy_rgb565_rows(&display, frame, 0, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    for (size_t i = 0; i < PSP_DISPLAY_EDRAM_BYTES / sizeof(*fake.memory); i++)
        CHECK(fake.memory[i] == UINT16_C(0xa5a5));
    CHECK(fake.flush_calls == 0 && fake.present_calls == 0);
    return true;
}

static bool test_player_pacing_credit_follows_success_not_format(void)
{
    CHECK(fake_reset());
    PspDisplay display;
    CHECK(psp_display_begin(&display, &fake_backend));
    unsigned observed = 0;
    CHECK(!psp_display_take_pacing_credit(&display, true, &observed));
    /* Software video uses RGB565; firmware video uses RGBA8888. Both
       publish through the same successful-vblank fence. */
    for (unsigned format = 0; format < 2; format++) {
        if (format != 0) {
            CHECK(psp_display_video_begin(&display));
            CHECK(psp_display_take_pacing_credit(&display, true, &observed));
        }
        CHECK(psp_display_publish(&display));
        CHECK(psp_display_take_pacing_credit(&display, true, &observed));
        CHECK(!psp_display_take_pacing_credit(&display, true, &observed));
        fake.present_result = -1;
        CHECK(!psp_display_publish(&display));
        CHECK(!psp_display_take_pacing_credit(&display, true, &observed));
        fake.present_result = 0;
        CHECK(psp_display_publish(&display));
        CHECK(psp_display_take_pacing_credit(&display, true, &observed));
        /* A pause/page turn consumes the observation without lending a
           stale credit to the next resumed player turn. */
        CHECK(psp_display_publish(&display));
        CHECK(!psp_display_take_pacing_credit(&display, false, &observed));
        CHECK(!psp_display_take_pacing_credit(&display, true, &observed));
    }
    display.presents = UINT32_MAX;
    display.rejections = 0;
    CHECK(!psp_display_take_pacing_credit(&display, false, &observed));
    CHECK(psp_display_publish(&display));
    CHECK(psp_display_take_pacing_credit(&display, true, &observed));
    return true;
}

static bool test_pixel_copy_preserves_padding_and_refuses_invalid_spans(void)
{
    _Alignas(16) unsigned char source[512], destination[640];
    for (size_t i = 0; i < sizeof(source); i++) source[i] = (unsigned char)(i * 197u);
    for (unsigned offset = 0; offset < 2; offset++) {
        for (unsigned eligible = 0; eligible < 2; eligible++) {
            memset(destination, 0xa5, sizeof(destination));
            CHECK(psp_display_copy_pixel_rows(destination + offset, 160,
                source + offset, 128, 64, 4, eligible != 0)
                == PSP_DISPLAY_ROW_COPY_MEMCPY);
            for (size_t i = 0; i < sizeof(destination); i++) {
                bool copied = i >= offset && (i - offset) / 160 < 4
                    && (i - offset) % 160 < 64;
                CHECK(destination[i] == (copied
                    ? source[offset + ((i - offset) / 160) * 128
                              + (i - offset) % 160] : 0xa5));
            }
        }
    }
    CHECK(psp_display_copy_pixel_rows(NULL, 0, NULL, 0, 0, 4, true)
          == PSP_DISPLAY_ROW_COPY_MEMCPY);
    CHECK(psp_display_copy_pixel_rows(NULL, 64, source, 64, 64, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_pixel_rows(destination, 63, source, 64, 64, 1, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_pixel_rows(destination, SIZE_MAX, source, 64, 64, 2, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_pixel_rows(destination, 64, source, SIZE_MAX, 64, 2, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_pixel_rows(source + 1, 64, source, 64, 64, 2, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    CHECK(psp_display_copy_pixel_rows(source, 64, source + 1, 64, 64, 2, true)
          == PSP_DISPLAY_ROW_COPY_REFUSED);
    return true;
}

int main(void)
{
    bool ok = test_pixel_copy_preserves_padding_and_refuses_invalid_spans()
        && test_player_pacing_credit_follows_success_not_format()
        && test_row_copy_preserves_pixels_padding_and_display_state()
        && test_serviced_publication_keeps_rotation_behind_the_latch()
        && test_row_copy_refuses_invalid_or_overlapping_bands()
        && test_cursor_cadence_excludes_idle_but_not_slow_motion()
        && test_publish_uses_next_frame_and_claims_the_mode()
        && test_rejected_present_is_a_failure_not_a_frame()
        && test_buffers_rotate_and_stay_distinct()
        && test_refused_mode_is_reported()
        && test_unusable_backend_is_refused()
        && test_publish_writes_back_before_scanout()
        && test_rearm_reasserts_last_front_without_rotation()
        && test_rearm_failure_is_observable()
        && test_video_surface_switches_format_and_buffers()
        && test_video_entry_avoids_visible_page_buffer()
        && test_video_surface_exit_failure_is_observable()
        && test_rearm_follows_the_active_surface();
    free(fake.memory);
    if (!ok) return 1;
    puts("psp-display-tests: ok");
    return 0;
}
