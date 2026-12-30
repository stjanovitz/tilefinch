#include "tilefinch/psp_display.h"
#include "tilefinch/pixel_math.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static uint32_t psp_display_content_epoch = 1u;

uint32_t psp_display_edram_content_epoch(void)
{
    return psp_display_content_epoch;
}

void psp_display_advance_edram_content_epoch(void)
{
    psp_display_content_epoch++;
    if (psp_display_content_epoch == 0u) psp_display_content_epoch = 1u;
}

bool psp_display_begin(PspDisplay *display, const PspDisplayBackend *backend)
{
    if (display == NULL) return false;
    display->backend = NULL;
    display->base = NULL;
    display->back_buffer = 0;
    display->presents = 0;
    display->rejections = 0;
    display->rearms = 0;
    display->rearm_failures = 0;
    display->first_error = 0;
    display->mode_error = 0;
    display->last_rearm_error = 0;
    display->surface = PSP_DISPLAY_SURFACE_RGB565;
    display->surface_entries = 0;
    display->surface_exits = 0;
    display->surface_failures = 0;
    display->last_surface_error = 0;
    if (backend == NULL || backend->compose_base == NULL
        || backend->set_mode == NULL
        || backend->set_frame_buffer == NULL) {
        return false;
    }
    display->backend = backend;

    /*
     * State the mode rather than inheriting whatever the launcher left.  A
     * refusal is recorded but not fatal: the caller may still want to run and
     * report, and the present accounting will show the consequence.
     */
    int mode = backend->set_mode(
        0, PSP_DISPLAY_SCREEN_WIDTH, PSP_DISPLAY_SCREEN_HEIGHT);
    if (mode < 0) display->mode_error = mode;

    display->base = backend->compose_base();
    return display->base != NULL && mode >= 0;
}

static uint16_t *buffer_at(const PspDisplay *display, unsigned index)
{
    if (display == NULL || display->base == NULL) return NULL;
    return display->base
        + (size_t) (index % PSP_DISPLAY_PAGE_BUFFER_COUNT)
            * PSP_DISPLAY_BUFFER_PIXELS;
}

static unsigned page_previous_buffer(unsigned index)
{
    return (index + PSP_DISPLAY_PAGE_BUFFER_COUNT - 1u)
        % PSP_DISPLAY_PAGE_BUFFER_COUNT;
}

/* The video layout starts at the base, over the page buffers it replaces; see
   the EDRAM plan in the header. Both aliases answer the same physical memory,
   so the arithmetic is a byte offset from whatever alias compose_base
   returned. */
static void *edram_at(const PspDisplay *display, size_t offset_bytes)
{
    if (display == NULL || display->base == NULL) return NULL;
    return (unsigned char *) display->base + offset_bytes;
}

static uint32_t *video_buffer_at(const PspDisplay *display, unsigned index)
{
    return (uint32_t *) edram_at(
        display,
        PSP_DISPLAY_VIDEO_BASE_BYTES
            + (size_t) (index % PSP_DISPLAY_VIDEO_BUFFER_COUNT)
                * PSP_DISPLAY_VIDEO_BUFFER_BYTES);
}

bool psp_display_video_active(const PspDisplay *display)
{
    return display != NULL
        && display->surface == PSP_DISPLAY_SURFACE_RGBA8888;
}

bool psp_display_take_pacing_credit(const PspDisplay *display, bool playing,
                                   unsigned *previous)
{
    unsigned completed = display->presents - display->rejections;
    bool credit = playing && completed != *previous;
    *previous = completed;
    return credit;
}

uint16_t *psp_display_back_buffer(const PspDisplay *display)
{
    if (display == NULL || psp_display_video_active(display)) return NULL;
    return buffer_at(display, display->back_buffer);
}

#if defined(_MIPS_ARCH_ALLEGREX)
static __attribute__((noinline)) void psp_display_copy_rows_vfpu(
    unsigned char *back, size_t destination_stride,
    const unsigned char *frame, size_t source_stride,
    size_t row_bytes, size_t rows)
{
    uint32_t saved[16] __attribute__((aligned(16)));
    /* Only loads/stores: prefixes are neither applied nor consumed. Save
       all four borrowed quads once for the entire band, including NaN bits. */
    __asm__ volatile (
        "sv.q C000,0(%0)\n" "sv.q C010,16(%0)\n"
        "sv.q C020,32(%0)\n" "sv.q C030,48(%0)\n"
        : : "r" (saved) : "memory");
    for (size_t y = 0; y < rows; y++) {
        const unsigned char *source = frame + y * source_stride;
        unsigned char *destination = back + y * destination_stride;
        for (size_t x = 0; x < row_bytes; x += 64u) {
            __asm__ volatile (
                "lv.q C000,0(%0)\n" "lv.q C010,16(%0)\n"
                "lv.q C020,32(%0)\n" "lv.q C030,48(%0)\n"
                "sv.q C000,0(%1)\n" "sv.q C010,16(%1)\n"
                "sv.q C020,32(%1)\n" "sv.q C030,48(%1)\n"
                : : "r" (source + x), "r" (destination + x) : "memory");
        }
    }
    __asm__ volatile (
        "lv.q C000,0(%0)\n" "lv.q C010,16(%0)\n"
        "lv.q C020,32(%0)\n" "lv.q C030,48(%0)\n"
        : : "r" (saved) : "memory");
}
#endif

PspDisplayRowCopyResult psp_display_copy_pixel_rows(
    unsigned char *destination, size_t destination_stride,
    const unsigned char *source, size_t source_stride,
    size_t row_bytes, size_t rows, bool vfpu_eligible)
{
    if (rows == 0 || row_bytes == 0) return PSP_DISPLAY_ROW_COPY_MEMCPY;
    if (destination == NULL || source == NULL
        || destination_stride < row_bytes || source_stride < row_bytes
        || (rows - 1u) > (SIZE_MAX - row_bytes) / destination_stride
        || (rows - 1u) > (SIZE_MAX - row_bytes) / source_stride)
        return PSP_DISPLAY_ROW_COPY_REFUSED;
    size_t destination_span = (rows - 1u) * destination_stride + row_bytes;
    size_t source_span = (rows - 1u) * source_stride + row_bytes;
    uintptr_t from = (uintptr_t) source, to = (uintptr_t) destination;
    if (from <= to ? to - from < source_span : from - to < destination_span)
        return PSP_DISPLAY_ROW_COPY_REFUSED;
#if defined(_MIPS_ARCH_ALLEGREX)
    if (vfpu_eligible && ((from | to | source_stride | destination_stride)
                          & 15u) == 0u && row_bytes % 64u == 0u) {
        psp_display_copy_rows_vfpu(destination, destination_stride, source,
                                   source_stride, row_bytes, rows);
        return PSP_DISPLAY_ROW_COPY_VFPU;
    }
#else
    (void) vfpu_eligible;
#endif
    for (size_t y = 0; y < rows; y++)
        memcpy(destination + y * destination_stride,
               source + y * source_stride, row_bytes);
    return PSP_DISPLAY_ROW_COPY_MEMCPY;
}

PspDisplayRowCopyResult psp_display_copy_rgb565_rows(
    PspDisplay *display, const uint16_t *frame, unsigned top, unsigned end,
    bool vfpu_eligible)
{
    uint16_t *back = psp_display_back_buffer(display);
    if (back == NULL || frame == NULL || top > end
        || end > PSP_DISPLAY_SCREEN_HEIGHT)
        return PSP_DISPLAY_ROW_COPY_REFUSED;
    if (top == end) return PSP_DISPLAY_ROW_COPY_MEMCPY;
    /* Reject overlap before either implementation writes anything. Integer
       differences avoid end-address overflow and unrelated-pointer ordering. */
    uintptr_t source = (uintptr_t) frame, destination = (uintptr_t) back;
    if (source <= destination
            ? destination - source < (size_t) PSP_DISPLAY_SCREEN_WIDTH
                  * PSP_DISPLAY_SCREEN_HEIGHT * sizeof(*frame)
            : source - destination < PSP_DISPLAY_BUFFER_PIXELS * sizeof(*back))
        return PSP_DISPLAY_ROW_COPY_REFUSED;
#if defined(_MIPS_ARCH_ALLEGREX)
    _Static_assert(PSP_DISPLAY_SCREEN_WIDTH % 32 == 0,
                   "VFPU row copies require whole 64-byte blocks");
    _Static_assert(PSP_DISPLAY_STRIDE % 8 == 0,
                   "VFPU destination rows must stay 16-byte aligned");
    if (vfpu_eligible && ((source | destination) & 15u) == 0u) {
        psp_display_copy_rows_vfpu(
            (unsigned char *) (back + (size_t) top * PSP_DISPLAY_STRIDE),
            PSP_DISPLAY_STRIDE * sizeof(*back),
            (const unsigned char *) (frame + (size_t) top * PSP_DISPLAY_SCREEN_WIDTH),
            PSP_DISPLAY_SCREEN_WIDTH * sizeof(*frame),
            PSP_DISPLAY_SCREEN_WIDTH * sizeof(*frame), end - top);
        return PSP_DISPLAY_ROW_COPY_VFPU;
    }
#else
    (void) vfpu_eligible;
#endif
    for (unsigned y = top; y < end; y++)
        memcpy(back + (size_t) y * PSP_DISPLAY_STRIDE,
               frame + (size_t) y * PSP_DISPLAY_SCREEN_WIDTH,
               PSP_DISPLAY_SCREEN_WIDTH * sizeof(*frame));
    return PSP_DISPLAY_ROW_COPY_MEMCPY;
}

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Hash of the back buffer outside the copied rows (padding and other rows),
   which a copy must leave untouched. */
static uint32_t validation_untouched_hash(
    const uint16_t *back, unsigned top, unsigned end)
{
    uint32_t hash = UINT32_C(2166136261);
    for (unsigned y = 0; y < PSP_DISPLAY_SCREEN_HEIGHT; y++) {
        unsigned first = y >= top && y < end ? PSP_DISPLAY_SCREEN_WIDTH : 0u;
        for (unsigned x = first; x < PSP_DISPLAY_STRIDE; x++) {
            hash ^= back[(size_t) y * PSP_DISPLAY_STRIDE + x];
            hash *= UINT32_C(16777619);
        }
    }
    return hash;
}

unsigned psp_display_validation_probe_pixel_copy(
    unsigned char *destination, size_t destination_stride,
    const unsigned char *source, size_t source_stride,
    size_t row_bytes, size_t rows)
{
#if defined(_MIPS_ARCH_ALLEGREX)
    uint32_t saved[16] __attribute__((aligned(16)));
    uint32_t sentinel[16] __attribute__((aligned(16)));
    uint32_t after[16] __attribute__((aligned(16)));
    uint32_t original_s, original_t, original_d, after_s, after_t, after_d;
    uint32_t ps = UINT32_C(0x000f4321), pt = UINT32_C(0x000e9876);
    uint32_t pd = UINT32_C(0x00000a5a);
    for (unsigned i = 0; i < 16u; i++)
        sentinel[i] = UINT32_C(0x7fc01234) ^ (i * UINT32_C(0x13579bdf));
    __asm__ volatile (
        "sv.q C000,0(%3)\n" "sv.q C010,16(%3)\n"
        "sv.q C020,32(%3)\n" "sv.q C030,48(%3)\n"
        "mfvc %0,$128\n" "mfvc %1,$129\n" "mfvc %2,$130\n"
        : "=&r" (original_s), "=&r" (original_t), "=&r" (original_d)
        : "r" (saved) : "memory");
    __asm__ volatile (
        "lv.q C000,0(%3)\n" "lv.q C010,16(%3)\n"
        "lv.q C020,32(%3)\n" "lv.q C030,48(%3)\n"
        "mtvc %0,$128\n" "mtvc %1,$129\n" "mtvc %2,$130\n"
        : : "r" (ps), "r" (pt), "r" (pd), "r" (sentinel) : "memory");
    PspDisplayRowCopyResult copied = psp_display_copy_pixel_rows(
        destination, destination_stride, source, source_stride,
        row_bytes, rows, true);
    __asm__ volatile (
        "sv.q C000,0(%3)\n" "sv.q C010,16(%3)\n"
        "sv.q C020,32(%3)\n" "sv.q C030,48(%3)\n"
        "mfvc %0,$128\n" "mfvc %1,$129\n" "mfvc %2,$130\n"
        : "=&r" (after_s), "=&r" (after_t), "=&r" (after_d)
        : "r" (after) : "memory");
    __asm__ volatile (
        "lv.q C000,0(%3)\n" "lv.q C010,16(%3)\n"
        "lv.q C020,32(%3)\n" "lv.q C030,48(%3)\n"
        "mtvc %0,$128\n" "mtvc %1,$129\n" "mtvc %2,$130\n"
        : : "r" (original_s), "r" (original_t), "r" (original_d),
            "r" (saved) : "memory");
    unsigned result = copied == PSP_DISPLAY_ROW_COPY_VFPU ? 0u : 1u;
    if (after_s != ps || after_t != pt || after_d != pd
        || memcmp(after, sentinel, sizeof(after)) != 0) result |= 4u;
    for (size_t y = 0; y < rows; y++)
        if (memcmp(destination + y * destination_stride,
                   source + y * source_stride, row_bytes) != 0)
            result |= 2u;
    return result;
#else
    return 1u;
#endif
}

unsigned psp_display_validation_probe_row_copy(
    PspDisplay *display, const uint16_t *frame, unsigned top, unsigned end)
{
    uint16_t *back = psp_display_back_buffer(display);
    if (back == NULL || frame == NULL || top >= end
        || end > PSP_DISPLAY_SCREEN_HEIGHT) return 1u;
    uint32_t untouched = validation_untouched_hash(back, top, end);
    unsigned result = psp_display_validation_probe_pixel_copy(
        (unsigned char *) (back + (size_t) top * PSP_DISPLAY_STRIDE),
        PSP_DISPLAY_STRIDE * sizeof(*back),
        (const unsigned char *) (frame + (size_t) top * PSP_DISPLAY_SCREEN_WIDTH),
        PSP_DISPLAY_SCREEN_WIDTH * sizeof(*frame),
        PSP_DISPLAY_SCREEN_WIDTH * sizeof(*frame), end - top);
    if (untouched != validation_untouched_hash(back, top, end)) result |= 8u;
    return result;
}
#endif

uint16_t *psp_display_front_buffer(const PspDisplay *display)
{
    if (display == NULL || psp_display_video_active(display)) return NULL;
    return buffer_at(display, page_previous_buffer(display->back_buffer));
}

uint32_t *psp_display_video_back_buffer(const PspDisplay *display)
{
    if (!psp_display_video_active(display)) return NULL;
    return video_buffer_at(display, display->back_buffer);
}

uint32_t *psp_display_video_front_buffer(const PspDisplay *display)
{
    if (!psp_display_video_active(display)) return NULL;
    return video_buffer_at(display, display->back_buffer ^ 1u);
}

bool psp_display_in_edram(const PspDisplay *display, const void *address)
{
    if (display == NULL || display->base == NULL || address == NULL)
        return false;
    /* Both aliases answer the same physical memory, so compare with the cache
       bit removed: a cached staging pointer and an uncached base still have
       to land in the same 2 MiB. */
    uintptr_t base = (uintptr_t) display->base & 0x1fffffffu;
    uintptr_t at = (uintptr_t) address & 0x1fffffffu;
    return at >= base && at - base < PSP_DISPLAY_EDRAM_BYTES;
}

uint32_t *psp_display_video_texture(const PspDisplay *display)
{
    if (!psp_display_video_active(display)) return NULL;
    return (uint32_t *) edram_at(
        display, PSP_DISPLAY_VIDEO_TEXTURE_BASE_BYTES);
}

uint16_t *psp_display_video_overlay_scratch(const PspDisplay *display)
{
    if (!psp_display_video_active(display)) return NULL;
    return (uint16_t *) edram_at(display, PSP_DISPLAY_OVERLAY_BASE_BYTES);
}

uint16_t *psp_display_video_aux(const PspDisplay *display)
{
    if (!psp_display_video_active(display)) return NULL;
    return (uint16_t *) edram_at(display, PSP_DISPLAY_VIDEO_AUX_BASE_BYTES);
}

size_t psp_display_video_aux_pixels(const PspDisplay *display)
{
    return psp_display_video_active(display)
        ? PSP_DISPLAY_VIDEO_AUX_BYTES / sizeof(uint16_t) : 0u;
}

/* Bytes one buffer of the active surface occupies, which is what has to be
   written back before scanout is pointed at it. */
static size_t surface_buffer_bytes(const PspDisplay *display)
{
    return psp_display_video_active(display)
        ? PSP_DISPLAY_VIDEO_BUFFER_PIXELS * sizeof(uint32_t)
        : PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t);
}

static int surface_format(const PspDisplay *display)
{
    return psp_display_video_active(display)
        ? PSP_DISPLAY_FORMAT_RGBA8888 : PSP_DISPLAY_FORMAT_RGB565;
}

static void *compose_buffer(const PspDisplay *display, unsigned index)
{
    return psp_display_video_active(display)
        ? (void *) video_buffer_at(display, index)
        : (void *) buffer_at(display, index);
}

#if defined(TILEFINCH_PSP_LATCH_PROBE) && defined(__PSP__)
#include <pspthreadman.h>

static PspDisplayValidationLogger latch_probe_logger;
static bool latch_probe_enabled;

typedef struct {
    uint32_t video;
    uint32_t caption;
    uint32_t bar;
} LatchProbeRegions;

void psp_display_set_validation_logger(PspDisplayValidationLogger logger)
{
    latch_probe_logger = logger;
}

void psp_display_set_latch_probe_enabled(bool enabled)
{
    latch_probe_enabled = enabled;
}

/*
 * Flicker probe: one line per latch, hashing the rows the reported flicker
 * lives in, exactly as scanout will read them. Regions are in screen rows;
 * pixel width comes from the active format. Post-fix diagnosis only; the
 * ordinary validation scenarios do not parse these lines.
 */
static uint32_t latch_probe_hash(const void *buffer, bool wide,
                                 int first_row, int end_row)
{
    const unsigned char *bytes = buffer;
    size_t row_bytes = (size_t) PSP_DISPLAY_STRIDE * (wide ? 4u : 2u);
    uint32_t hash = 2166136261u;
    for (int row = first_row; row < end_row; row++) {
        const unsigned char *line = bytes + (size_t) row * row_bytes;
        for (size_t at = 0; at < 480u * (wide ? 4u : 2u); at++) {
            hash ^= line[at];
            hash *= 16777619u;
        }
    }
    return hash;
}

static LatchProbeRegions latch_probe_regions(const void *buffer, bool wide)
{
    return (LatchProbeRegions) {
        .video = latch_probe_hash(buffer, wide, 40, 80),
        .caption = latch_probe_hash(buffer, wide, 140, 203),
        .bar = latch_probe_hash(buffer, wide, 203, 272)
    };
}

static void latch_probe(const PspDisplay *display, const void *buffer,
                        unsigned index)
{
    static unsigned sequence;
    static LatchProbeRegions recorded[PSP_DISPLAY_PAGE_BUFFER_COUNT];
    static bool recorded_valid[PSP_DISPLAY_PAGE_BUFFER_COUNT];
    static bool recorded_wide;
    static bool recorded_format_valid;
    if (latch_probe_logger == NULL || !latch_probe_enabled) return;
    bool wide = psp_display_video_active(display);
    if (!recorded_format_valid || recorded_wide != wide) {
        memset(recorded_valid, 0, sizeof(recorded_valid));
        recorded_wide = wide;
        recorded_format_valid = true;
    }
    unsigned count = wide ? PSP_DISPLAY_VIDEO_BUFFER_COUNT
                          : PSP_DISPLAY_PAGE_BUFFER_COUNT;
    unsigned front_index = (index + count - 1u) % count;
    if (front_index < PSP_DISPLAY_PAGE_BUFFER_COUNT
        && recorded_valid[front_index]) {
        void *front = compose_buffer(display, front_index);
        LatchProbeRegions current = latch_probe_regions(front, wide);
        const LatchProbeRegions *old = &recorded[front_index];
        if (old->video != current.video || old->caption != current.caption
            || old->bar != current.bar) {
            char changed[32];
            size_t used = 0;
#define APPEND_CHANGED(name) do { \
    int wrote = snprintf(changed + used, sizeof(changed) - used, \
                         "%s%s", used == 0 ? "" : ",", (name)); \
    if (wrote > 0 && (size_t) wrote < sizeof(changed) - used) \
        used += (size_t) wrote; \
} while (0)
            if (old->video != current.video) APPEND_CHANGED("video");
            if (old->caption != current.caption) APPEND_CHANGED("caption");
            if (old->bar != current.bar) APPEND_CHANGED("bar");
#undef APPEND_CHANGED
            latch_probe_logger(
                "tilefinch-latch-recheck: n=%u buffer=%u changed=%s "
                "old=%08x/%08x/%08x new=%08x/%08x/%08x\n",
                sequence, front_index, changed,
                old->video, old->caption, old->bar,
                current.video, current.caption, current.bar);
        }
    }
    LatchProbeRegions next = latch_probe_regions(buffer, wide);
    if (index < PSP_DISPLAY_PAGE_BUFFER_COUNT) {
        recorded[index] = next;
        recorded_valid[index] = true;
    }
    latch_probe_logger(
        "tilefinch-latch: n=%u us=%llu thread=0x%08x buffer=%u format=%s "
        "video=%08x caption=%08x bar=%08x\n",
        sequence++,
        (unsigned long long) sceKernelGetSystemTimeWide(),
        (unsigned) sceKernelGetThreadId(), index, wide ? "8888" : "565",
        next.video, next.caption, next.bar);
}
#else
#if defined(TILEFINCH_PSP_VALIDATION_LOG) \
    || defined(TILEFINCH_PSP_LATCH_PROBE)
void psp_display_set_validation_logger(PspDisplayValidationLogger logger)
{
    (void) logger;
}

void psp_display_set_latch_probe_enabled(bool enabled)
{
    (void) enabled;
}
#endif
static void latch_probe(const PspDisplay *display, const void *buffer,
                        unsigned index)
{
    (void) display;
    (void) buffer;
    (void) index;
}
#endif

/* Flush and queue one complete buffer for the next vertical boundary, then
   wait until that boundary has occurred before allowing its old front to be
   reused.  Waiting first and requesting NEXT_FRAME afterward leaves software
   one boundary ahead of scanout: the following compose can then overwrite a
   buffer while the panel is still reading it, which appears as a horizontal
   band through otherwise opaque chrome.  Shared by publish, rearm, and the
   return from the video surface so the three cannot disagree about ordering,
   format, or the sync flag. */
static int latch_buffer(PspDisplay *display, unsigned index,
    PspDisplayWaitService service, void *context)
{
    void *buffer = compose_buffer(display, index);
    if (buffer == NULL) return -1;
    if (display->backend->flush_range != NULL) {
        display->backend->flush_range(
            buffer, surface_buffer_bytes(display));
    }
    latch_probe(display, buffer, index);
    int result = display->backend->set_frame_buffer(
        buffer, PSP_DISPLAY_STRIDE, surface_format(display),
        PSP_DISPLAY_SYNC_NEXT_FRAME);
    if (result >= 0 && service != NULL
        && display->backend->wait_vblank_serviced != NULL) {
        display->backend->wait_vblank_serviced(
            buffer, PSP_DISPLAY_STRIDE, surface_format(display),
            service, context);
    } else if (result >= 0 && display->backend->wait_vblank != NULL) {
        display->backend->wait_vblank();
    }
    return result;
}

TILEFINCH_PIXEL_INLINE uint32_t page_pixel_8888(uint16_t p)
{
    unsigned r = tilefinch_rgb565_red_code(p), g = tilefinch_rgb565_green_code(p);
    unsigned b = tilefinch_rgb565_blue_code(p);
    return UINT32_C(0xff000000) | ((r << 3) | (r >> 2))
        | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16);
}

static void expand_page_bridge(uint32_t *dest, const uint16_t *source)
{
    _Static_assert(PSP_DISPLAY_BUFFER_PIXELS % 2 == 0, "whole scanout pairs");
    /* Page slots share the word-aligned video allocation. Solid runs in the
       loading UI usually repeat the previous pair. memcpy preserves aliasing
       and the two lanes' native memory order. */
    uint32_t previous = 0, first = UINT32_C(0xff000000), second = first;
    for (size_t i = 0; i < PSP_DISPLAY_BUFFER_PIXELS; i += 2) {
        uint32_t pair;
#if defined(__GNUC__) || defined(__clang__)
        __builtin_memcpy(&pair, __builtin_assume_aligned(source + i, _Alignof(uint32_t)), sizeof(pair));
#else
        memcpy(&pair, source + i, sizeof(pair));
#endif
        if (pair != previous) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            /* Keep the two halfwords in registers on Allegrex. */
            first = page_pixel_8888((uint16_t)pair);
            second = page_pixel_8888((uint16_t)(pair >> 16));
#else
            uint16_t lanes[2];
            memcpy(lanes, &pair, sizeof(pair));
            first = page_pixel_8888(lanes[0]);
            second = page_pixel_8888(lanes[1]);
#endif
            previous = pair;
        }
        dest[i] = first;
        dest[i + 1] = second;
    }
}

bool psp_display_video_begin(PspDisplay *display)
{
    if (display == NULL || display->backend == NULL
        || display->base == NULL) return false;
    if (psp_display_video_active(display)) return true;
    /* The video pair overlays the page triple: video slot 0 covers page slots
       0 and 1, while video slot 1 starts at page slot 2. The first video
       compose must not overwrite the page buffer scanout is still reading.
       Choose the other region from the current page front.

       Merely changing the format of the next decoded publish is not atomic on
       the physical panel: hardware showed one scan where the upper rows had
       adopted 8888 while the lower rows still interpreted the old 565
       surface. Preserve the loading UI across that boundary by expanding its
       complete visible page into the disjoint video buffer and latching that
       visually equivalent bridge frame first. Only after the latch may the
       caller draw a decoded picture into the other video buffer. */
    unsigned page_back = display->back_buffer;
    unsigned page_front = page_previous_buffer(display->back_buffer);
    unsigned video_bridge = page_front == 2u ? 0u : 1u;
    const uint16_t *source = buffer_at(display, page_front);
    uint32_t *bridge = video_buffer_at(display, video_bridge);
    if (source == NULL || bridge == NULL) return false;
    expand_page_bridge(bridge, source);
    display->back_buffer = video_bridge;
    psp_display_advance_edram_content_epoch();
    display->surface = PSP_DISPLAY_SURFACE_RGBA8888;
    int result = latch_buffer(display, video_bridge, NULL, NULL);
    display->presents++;
    if (result < 0) {
        display->rejections++;
        if (display->first_error == 0) display->first_error = result;
        display->surface_failures++;
        display->last_surface_error = result;
        display->surface = PSP_DISPLAY_SURFACE_RGB565;
        display->back_buffer = page_back;
        return false;
    }
    display->back_buffer = video_bridge ^ 1u;
    display->surface_entries++;
    return true;
}

bool psp_display_video_end(PspDisplay *display)
{
    if (display == NULL || display->backend == NULL
        || display->base == NULL) return false;
    if (!psp_display_video_active(display)) return true;
    display->surface = PSP_DISPLAY_SURFACE_RGB565;
    display->surface_exits++;
    /*
     * Unlike entering, leaving cannot wait for the next publish. The
     * composers that follow write the 16-bit buffers, at a different address,
     * and a panel still latched on the video surface while they do is the
     * whole screen turned to noise.
     *
     * The video layout overlays the page triple: video slot 0 covers page
     * slots 0 and 1, while video slot 1 covers page slot 2. While video is
     * active, the live scanned-out frame is video slot `back_buffer ^ 1`.
     * Clear and latch a 16-bit page slot that is disjoint from that live
     * video front buffer: when video back is 0 (live front is video 1),
     * page slot 0 is disjoint; when video back is 1 (live front is video 0),
     * page slot 2 is disjoint. Update back_buffer to the next page slot so
     * front/back accessors remain consistent.
     */
    unsigned front_index = display->back_buffer == 0u ? 0u : 2u;
    display->back_buffer = (front_index + 1u) % PSP_DISPLAY_PAGE_BUFFER_COUNT;
    uint16_t *front = buffer_at(display, front_index);
    if (front != NULL)
        memset(front, 0, PSP_DISPLAY_BUFFER_PIXELS * sizeof(*front));
    int result = latch_buffer(display, front_index, NULL, NULL);
    if (result < 0) {
        display->surface_failures++;
        display->last_surface_error = result;
        return false;
    }
    return true;
}

bool psp_display_publish(PspDisplay *display)
{
    return psp_display_publish_serviced(display, NULL, NULL);
}

bool psp_display_publish_serviced(PspDisplay *display,
    PspDisplayWaitService service, void *context)
{
    if (display == NULL || display->backend == NULL
        || display->base == NULL) return false;

    /* Scanout reads physical memory and does not snoop the CPU cache, so the
       composed buffer has to be written back before the address is handed
       over. Skipping this is what made composing through the uncached alias
       look necessary. Publish only a completely composed buffer: waiting for
       the address for the next vblank and waiting until that latch completes
       is what keeps a half-drawn title bar off the panel. */
    int result = latch_buffer(display, display->back_buffer, service, context);

    display->presents++;
    if (result < 0) {
        display->rejections++;
        if (display->first_error == 0) display->first_error = result;
        /* Do not rotate: the buffer the panel is showing did not change, so
           the next compose must not treat it as the free one. */
        return false;
    }
    if (psp_display_video_active(display))
        display->back_buffer ^= 1u;
    else
        display->back_buffer =
            (display->back_buffer + 1u) % PSP_DISPLAY_PAGE_BUFFER_COUNT;
    return true;
}

bool psp_display_rearm(PspDisplay *display)
{
    if (display == NULL || display->backend == NULL
        || display->base == NULL) return false;
    display->rearms++;
    display->last_rearm_error = 0;

    int result = display->backend->set_mode(
        0, PSP_DISPLAY_SCREEN_WIDTH, PSP_DISPLAY_SCREEN_HEIGHT);
    unsigned front_index = psp_display_video_active(display)
        ? display->back_buffer ^ 1u
        : page_previous_buffer(display->back_buffer);
    if (result >= 0) result = latch_buffer(display, front_index, NULL, NULL);
    if (result < 0) {
        display->rearm_failures++;
        display->last_rearm_error = result;
        return false;
    }
    return true;
}

bool psp_display_healthy(const PspDisplay *display)
{
    if (display == NULL) return false;
    return display->backend != NULL && display->base != NULL
        && display->mode_error == 0 && display->rejections == 0
        && display->rearm_failures == 0 && display->surface_failures == 0;
}

#if defined(__PSP__)

/* PSPSDK's display enumerators exceed int, which -Wpedantic reports before
   C23. Keep the strict warnings for this file's own code. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pspdisplay.h>
#include <pspge.h>
#include <pspkernel.h>
#pragma GCC diagnostic pop

_Static_assert(PSP_DISPLAY_FORMAT_RGB565 == PSP_DISPLAY_PIXEL_FORMAT_565,
               "the shared RGB565 format must match the PSPSDK enumeration");
_Static_assert(PSP_DISPLAY_FORMAT_RGBA8888 == PSP_DISPLAY_PIXEL_FORMAT_8888,
               "the shared 8888 format must match the PSPSDK enumeration");
_Static_assert(PSP_DISPLAY_SYNC_NEXT_FRAME == PSP_DISPLAY_SETBUF_NEXTFRAME,
               "the shared sync mode must match the PSPSDK enumeration");
/* Every surface this file hands out has to be inside the 2 MiB the hardware
   has. Checked here rather than trusted: the arithmetic is in the header and
   nothing else would notice it growing. */
_Static_assert(
    PSP_DISPLAY_VIDEO_AUX_BASE_BYTES
        <= PSP_DISPLAY_EDRAM_BYTES,
    "the video layout must fit the PSP's 2 MiB of EDRAM");
_Static_assert(
    PSP_DISPLAY_BUFFER_PIXELS * sizeof(uint16_t)
        * PSP_DISPLAY_PAGE_BUFFER_COUNT
        <= PSP_DISPLAY_EDRAM_BYTES,
    "the page layout must fit the PSP's 2 MiB of EDRAM");
/* The texture is only worth moving here if it holds the whole shipping
   geometry: 512 columns of the tallest admitted surface. */
_Static_assert(
    PSP_DISPLAY_VIDEO_TEXTURE_BYTES >= (size_t) 512 * 272 * 4,
    "the EDRAM texture staging must hold one 512x272 32-bit surface");

static void *system_compose_base(void)
{
    /* The ordinary cached alias: the CPU gets full-speed burst writes, and
       flush_range below makes the result visible to scanout. */
    return sceGeEdramGetAddr();
}

static void system_flush_range(void *address, size_t bytes)
{
    sceKernelDcacheWritebackRange(address, bytes);
}

static int system_set_mode(int mode, int width, int height)
{
    return sceDisplaySetMode(mode, width, height);
}

static int system_set_frame_buffer(void *address, int stride, int format,
                                   int sync)
{
    return sceDisplaySetFrameBuf(address, stride, format, sync);
}

static void system_wait_vblank(void)
{
    sceDisplayWaitVblankStart();
}

static void system_wait_vblank_serviced(void *buffer, int stride, int format,
    PspDisplayWaitService service, void *context)
{
    /* Observe the actual front, not a guessed vcount deadline: the boundary
       may pass between queuing and entering this wait. Cached/uncached VRAM
       aliases describe the same physical scanout address. Never rotate early
       on a failed query, unsupported address, or exhausted polling bound. */
    for (unsigned poll = 0; poll < 32u; poll++) {
        void *front = NULL;
        int front_stride = 0, front_format = 0;
        int result = sceDisplayGetFrameBuf(
            &front, &front_stride, &front_format, 0);
        if (result < 0) break;
        if (((uintptr_t) front & UINT32_C(0x1fffffff))
                == ((uintptr_t) buffer & UINT32_C(0x1fffffff))
            && front_stride == stride && front_format == format) return;
        if (service != NULL && (poll & 1u) == 0u) service(context);
        if (sceKernelDelayThread(500u) < 0) break;
    }
    system_wait_vblank();
}

static const PspDisplayBackend system_backend = {
    .compose_base = system_compose_base,
    .flush_range = system_flush_range,
    .set_mode = system_set_mode,
    .set_frame_buffer = system_set_frame_buffer,
    .wait_vblank = system_wait_vblank,
    .wait_vblank_serviced = system_wait_vblank_serviced
};

const PspDisplayBackend *psp_display_system_backend(void)
{
    return &system_backend;
}

#else

const PspDisplayBackend *psp_display_system_backend(void)
{
    return NULL;
}

#endif
