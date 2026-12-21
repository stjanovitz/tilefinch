/* Probe bodies for progressive_preview.inc (src/tf_probe.h): the
   preview skip, SVG and paint lines, which read the document stream's
   private record. Only a PSP validation build reads this file. */
TF_PROBE_SEAM_BODIES;

/* Why a reader scrolled toward the end of the preview is not getting a
   deeper one: logged when the reason changes. */
static void tf_probe_navigation_preview_skip(
    NavigationDocumentStream *stream, const char *reason)
{
    static const char *last_reason;
    if (stream->session->provisional_reader_y <= 0
        || navigation_stream_live_preview(stream) == NULL
        || reason == last_reason) return;
    last_reason = reason;
    char line[160];
    snprintf(line, sizeof(line),
             "tilefinch-preview-skip: at=%llums reason=%s reader=%d "
             "bytes=%zu",
             (unsigned long long) (stream->session->navigation_started_us != 0
                 ? (navigation_now_us()
                    - stream->session->navigation_started_us) / 1000u : 0u),
             reason, stream->session->provisional_reader_y,
             stream->parsed_body_bytes);
    tilefinch_platform_log_message(line);
}

/* The inline SVGs of a painted preview. */
static void tf_probe_navigation_preview_svgs(
    const NavigationDocumentStream *stream, const NavigationSession *session,
    size_t count, size_t added, bool rasterized, bool painted,
    uint64_t raster_elapsed)
{
    {
        char line[320];
        const ExternalImageStats *svg_stats = &stream->preview_svgs.stats;
        snprintf(line, sizeof(line),
                 "tilefinch-preview-svg: at=%llums slots=%zu added=%zu "
                 "rasterized=%d painted=%d raster=%lluus "
                 "serialize-total=%lluus rasterize-total=%lluus "
                 "parse-total=%lluus nsvg-raster-total=%lluus "
                 "cooperate-total=%lluus",
                 (unsigned long long) (session->navigation_started_us != 0
                     ? (navigation_now_us() - session->navigation_started_us)
                           / 1000u : 0u),
                 count, added, rasterized ? 1 : 0, painted ? 1 : 0,
                 (unsigned long long) raster_elapsed,
                 (unsigned long long) svg_stats->inline_svg_serialize_us,
                 (unsigned long long) svg_stats->inline_svg_rasterize_us,
                 (unsigned long long) svg_stats->inline_svg_parse_us,
                 (unsigned long long) svg_stats->inline_svg_raster_us,
                 (unsigned long long) svg_stats->inline_svg_cooperate_us);
        tilefinch_platform_log_message(line);
    }
}

/* One preview paint: what the policy chose and what it cost. */
static void tf_probe_navigation_preview_paint(
    const NavigationDocumentStream *stream, const NavigationSession *session,
    const PreviewDecision *decision, const NavigationRetainedPreview *slot,
    bool retains, bool painted, int preview_limit, bool truncated,
    uint64_t layout_elapsed, uint64_t paint_elapsed)
{
    {
        char line[256];
        snprintf(line, sizeof(line),
                 "tilefinch-preview-paint: at=%llums action=%s phase=%d "
                 "retains=%d painted=%d limit=%d end=%d truncated=%d "
                 "reader=%d bytes=%zu layout=%lluus paint=%lluus",
                 (unsigned long long) (session->navigation_started_us != 0
                     ? (navigation_now_us() - session->navigation_started_us)
                           / 1000u : 0u),
                 decision->action == PREVIEW_ACTION_EXTEND ? "extend"
                     : decision->action == PREVIEW_ACTION_REFRESH ? "refresh"
                     : "first",
                 (int) stream->preview_policy.phase,
                 retains ? 1 : 0,
                 painted ? 1 : 0, preview_limit, slot->content_end_y,
                 truncated ? 1 : 0, session->provisional_reader_y,
                 stream->parsed_body_bytes,
                 (unsigned long long) layout_elapsed,
                 (unsigned long long) paint_elapsed);
        tilefinch_platform_log_message(line);
    }
}
