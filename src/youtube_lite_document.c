/* The YouTube provider's documents: the HTML they are written in
   (header, result rows, watch intro, description, comments, topics,
   search filters and chapters) and the cooperative build that walks a
   response in bounded pumps and emits it. Includes
   youtube_library.inc (account controls and playlist rows),
   youtube_navigation.inc (search filters and chapters),
   youtube_related.inc (watch-next extras and the owner card) and
   youtube_channel.inc (channel pages). Part of the YouTube provider
   (src/youtube_lite_private.h). */

#include "youtube_lite_private.h"

static bool lite_html_reserve(YoutubeLiteHtml *html, size_t addition)
{
    if (html->failed || addition > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || html->length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - addition) {
        html->failed = true;
        return false;
    }
    size_t needed = html->length + addition + 1u;
    if (needed <= html->capacity) return true;
    const size_t maximum_capacity =
        YOUTUBE_LITE_MAXIMUM_HTML_BYTES + 1u;
    size_t capacity = html->capacity == 0 ? 4096u : html->capacity;
    while (capacity < needed && capacity < maximum_capacity) {
        capacity = capacity > maximum_capacity / 2u
            ? maximum_capacity : capacity * 2u;
    }
    char *grown = budget_realloc_category(
        html->budget, BUDGET_CATEGORY_RESOURCE, html->data, capacity);
    if (grown == NULL) {
        html->failed = true;
        return false;
    }
    html->data = grown;
    html->capacity = capacity;
    return true;
}

bool youtube_lite_html_bytes(YoutubeLiteHtml *html,
                            const char *text, size_t length)
{
    if (!lite_html_reserve(html, length)) return false;
    memcpy(html->data + html->length, text, length);
    html->length += length;
    html->data[html->length] = '\0';
    return true;
}

bool youtube_lite_html_text(YoutubeLiteHtml *html, const char *text)
{
    return youtube_lite_html_bytes(html, text, strlen(text));
}

static bool lite_html_vformat(YoutubeLiteHtml *html, bool localized,
                             const char *format, va_list arguments)
    __attribute__((format(printf, 3, 0)));
static bool lite_html_ui_format(YoutubeLiteHtml *html, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool lite_html_vformat(YoutubeLiteHtml *html, bool localized,
                             const char *format, va_list arguments)
{
    char buffer[1024];
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    return length >= 0 && (size_t) length < sizeof(buffer)
        && (localized ? youtube_lite_html_ui_markup(html, buffer)
                      : youtube_lite_html_bytes(html, buffer, (size_t) length));
}

bool youtube_lite_html_format(YoutubeLiteHtml *html, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    bool okay = lite_html_vformat(html, false, format, arguments);
    va_end(arguments);
    return okay;
}

static bool lite_html_ui_format(YoutubeLiteHtml *html, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    bool okay = lite_html_vformat(html, true, format, arguments);
    va_end(arguments);
    return okay;
}

bool youtube_lite_html_escape_bytes(YoutubeLiteHtml *html, const char *text,
                                   size_t length)
{
    const unsigned char *at = (const unsigned char *) text;
    const unsigned char *end = at + length;
    for (; at < end; at++) {
        const char *escaped = NULL;
        if (*at == '&') escaped = "&amp;";
        else if (*at == '<') escaped = "&lt;";
        else if (*at == '>') escaped = "&gt;";
        else if (*at == '"') escaped = "&quot;";
        else if (*at == '\'') escaped = "&#39;";
        if (escaped != NULL) {
            if (!youtube_lite_html_text(html, escaped)) return false;
        } else if (!youtube_lite_html_bytes(html, (const char *) at, 1)) {
            return false;
        }
    }
    return true;
}

bool youtube_lite_html_escape(YoutubeLiteHtml *html, const char *text)
{
    return youtube_lite_html_escape_bytes(html, text, strlen(text));
}

/* A position or length in a video: M:SS, or H:MM:SS from an hour on. */
static const char *lite_clock(char text[16], unsigned seconds)
{
    unsigned hours = seconds / 3600u;
    int used = hours != 0 ? snprintf(text, 16, "%u:%02u:", hours, seconds / 60u % 60u)
        : snprintf(text, 16, "%u:", seconds / 60u);
    snprintf(text + used, 16u - (size_t) used, "%02u", seconds % 60u);
    return text;
}

/* Only the surrounding markup is trusted. Keep the same escaping and
   allocation-failure handling for card, channel and detail metadata. */
static bool lite_html_wrapped(YoutubeLiteHtml *html, const char *before,
                              const char *value, const char *after)
{
    return youtube_lite_html_text(html, before) && youtube_lite_html_escape(html, value)
        && youtube_lite_html_text(html, after);
}

/* The icon name is native-template data, never service content. Small vector
   silhouettes have a box-painted fallback when optional images are disabled
   or refused. No font pack or network request is needed for either path. */
static bool lite_html_action_content(YoutubeLiteHtml *html,
    const char *label, const char *icon)
{
    static const struct { const char *name, *shape; } icons[] = {
        {"bell", "<path d='M18 9a6 6 0 0 0-12 0c0 6-2 6-2 8h16c0-2-2-2-2-8M10 20a2 2 0 0 0 4 0'/>"},
        {"bell-on", "<path fill='#eee' d='M18 9a6 6 0 0 0-12 0c0 6-2 6-2 8h16c0-2-2-2-2-8'/><path d='M10 20a2 2 0 0 0 4 0'/>"},
        {"like", "<path d='M7 10v11H3V10h4Zm0 0 5-8c2 0 3 1 2 4l-1 4h6c1 0 2 1 2 2l-2 7c0 1-1 2-2 2H7'/>"},
        {"clock", "<circle cx=12 cy=12 r=9/><path d='M12 7v5l4 2'/>"},
        {"playlist", "<path d='M4 5h12M4 10h12M4 15h7M17 14v7M13.5 17.5h7'/>"},
        {"download", "<path d='M12 3v12M7 10l5 5 5-5M4 17v4h16v-4'/>"},
        {"more", "<circle cx=4 cy=12 r=1.5/><circle cx=12 cy=12 r=1.5/><circle cx=20 cy=12 r=1.5/>"}
    };
    const char *shape = NULL;
    for (size_t i = 0; icon != NULL && i < sizeof(icons) / sizeof(icons[0]); i++)
        if (strcmp(icon, icons[i].name) == 0) { shape = icons[i].shape; break; }
    if (icon != NULL && shape == NULL) return false;
    const char *translated = tilefinch_ui_logical_text(label);
    return lite_html_wrapped(html, "aria-label=\"", translated, "\" title=\"")
        && youtube_lite_html_escape(html, translated)
        && youtube_lite_html_text(html, "\">")
        && (icon == NULL ? youtube_lite_html_escape(html, translated)
            : youtube_lite_html_format(html, "<span aria-hidden=true class=\"action-icon icon-%s\">"
                "<i class=a></i><i class=b></i><i class=c></i>%s", icon,
                strcmp(icon, "playlist") == 0 ? "<i class=d></i>" : "")
                && youtube_lite_html_text(html, "<svg class=action-vector aria-hidden=true xmlns='http://www.w3.org/2000/svg' "
                    "width=20 height=20 viewBox='0 0 24 24'><rect width=24 height=24 fill='#0f0f0f'/>"
                    "<g fill=none stroke='#eee' stroke-width='1.6' stroke-linecap=round stroke-linejoin=round>")
                && youtube_lite_html_text(html, shape) && youtube_lite_html_text(html, "</g></svg></span>"));
}

/* Only trusted native templates use {{English key}}. Values are escaped as
   data, including inside quoted attributes; author text never enters here.
   Format arguments in these templates are validated IDs or numeric values. */
bool youtube_lite_html_ui_markup(YoutubeLiteHtml *html, const char *markup)
{
    const char *at = markup, *start;
    while ((start = strstr(at, "{{")) != NULL) {
        const char *end = strstr(start + 2, "}}");
        char key[256];
        if (end == NULL || end - start - 2 >= (ptrdiff_t) sizeof(key)) return false;
        size_t length = (size_t)(end - start - 2);
        memcpy(key, start + 2, length);
        key[length] = '\0';
        if (!youtube_lite_html_bytes(html, at, (size_t)(start - at))
            || !youtube_lite_html_escape(html, tilefinch_ui_logical_text(key))) return false;
        at = end + 2;
    }
    return youtube_lite_html_text(html, at);
}

static bool lite_html_continuation_link(
    YoutubeLiteHtml *html, const char *base_url, const char *token,
    const char *label)
{
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u] = {0};
    return base_url != NULL && token != NULL && token[0] != '\0'
        && label != NULL
        && youtube_lite_url_encode(token, encoded, sizeof(encoded))
        && youtube_lite_html_text(html, "<p><a class=more href=\"")
        && youtube_lite_html_escape(html, base_url)
        && youtube_lite_html_text(html, encoded)
        && lite_html_wrapped(html, "\">", tilefinch_ui_logical_text(label), "</a></p>");
}

static bool lite_html_search_filters(YoutubeLiteHtml *, const char *, const char *);

bool youtube_lite_html_header(YoutubeLiteHtml *html, const char *query,
                             const char *page_title,
                             bool search_autofocus,
                             bool compact_results, bool signed_in, unsigned page,
                             const char *filter_url)
{
    static const char prefix[] =
        "<!doctype html><html><head><meta charset=utf-8>"
        "<meta name=viewport content=\"width=device-width,initial-scale=1\">"
        "<title>";
    static const char style[] =
        "</title><style>"
        "*{box-sizing:border-box}html{background:#0f0f0f;color:#f1f1f1}"
        "body{margin:0;font-family:Arial,sans-serif;font-size:14px}"
        "header{background:#0f0f0f;border-bottom:1px solid #333;padding:8px 10px}"
        ".top{display:flex;align-items:baseline;gap:10px;margin-bottom:8px}"
        ".brand{color:#fff;text-decoration:none;font-size:19px;font-weight:bold}"
        ".account{color:#ddd;text-decoration:none;font-size:12px;padding:5px}";
    static const char account_header_style[] =
        ".account-menu{position:relative}.account-menu summary{list-style:none;font-weight:normal}"
        ".account-panel{position:fixed;left:10px;top:36px;width:calc(100% - 20px);max-width:460px;z-index:3;background:#222;border:1px solid #666;padding:10px}"
        ".account-panel h2{font-size:16px;line-height:20px;margin:0 0 4px}"
        ".account-panel p{font-size:12px;line-height:16px;margin:4px 0}"
        ".account-panel a{display:inline-block;color:#ddd;font-size:13px;line-height:18px;margin:3px 10px 3px 0}";
    static const char header_tail[] =
        ".feed-status{font-size:11px;white-space:nowrap;height:16px;color:#aaa}"
        ".feed-refresh{color:#ddd;font-size:12px;display:inline-block;white-space:nowrap;margin:4px 0 10px}"
        ".feed-home{position:relative}.feed-home h1{padding-right:130px}"
        ".feed-home .feed-refresh.corner{position:absolute;right:10px;top:18px;margin:0}"
        ".watch-progress{position:absolute;left:0;bottom:0;width:100%;height:3px;background:#666}"
        ".watch-progress-fill{display:block;height:3px;background:#f33}"
        "form{display:flex;gap:6px;width:100%}";
    static const char filters_style[] =
        /* The two forms are siblings. Only the disclosure sits in the
           search row; the open panel pushes the results down normally. */
        ".search-line{position:relative}.search-line form{gap:50px}"
        ".search-line input{width:calc(100% - 126px)}"
        ".search-line button{background:#222;color:#fff;border:1px solid #666}"
        ".search-filters summary{display:block;list-style:none;position:absolute;"
        "right:82px;top:0;width:38px;height:32px;border:1px solid #666;border-radius:16px}"
        ".filtered summary,.search-filters[open] summary{background:#254663;border-color:#75beff}"
        ".search-filters i{position:absolute;display:block;left:9px;width:18px;height:2px;background:#eee}"
        ".search-filters b{position:absolute;display:block;top:-2px;width:6px;height:6px;border-radius:3px;background:#eee}"
        ".search-filters form{display:block;border:1px solid #555;border-radius:6px;"
        "margin-top:6px;padding:10px}.filter-fields{display:flex;gap:8px}"
        ".filter-field{flex:1;min-width:0}.filter-label{display:block;font-size:12px;line-height:18px;margin:4px 0 2px}"
        ".search-filters select{width:100%;height:30px;line-height:20px;padding:4px 8px;background:#222;color:#fff;border:1px solid #777}"
        ".search-filters button{width:auto;min-width:110px;max-width:100%;margin-top:8px}"
        ".filter-reset{display:inline-block;margin-left:12px;padding:6px 0}";
    static const char form_style[] =
        "input{flex:none;width:calc(100% - 82px);min-width:0;"
        "background:#181818;color:#fff;"
        "border:1px solid #666;border-radius:16px;height:32px;"
        "line-height:16px;padding:8px 11px 6px}"
        "input:focus,button:focus,summary:focus,.icon-action:focus,.comments-link:focus{outline:2px solid #fff;outline-offset:1px}"
        "button,.play{background:#eee;color:#111;border:0;border-radius:16px;"
        "text-decoration:none}.play{padding:7px 13px}"
        "button{flex:none;width:76px;height:32px;padding:0 13px;"
        "line-height:32px;text-align:center;font-family:inherit;font-size:14px}"
        "main{padding:10px;max-width:720px;margin:0 auto}"
        "h1{font-size:18px;margin:4px 0 12px}h2{font-size:16px}"
        ".hint,.meta,.empty{color:#aaa}.empty{padding:20px 0;line-height:1.5}";
    static const char content_style[] =
        ".result-row{display:flex;gap:7px;align-items:center;margin:0 0 8px;min-height:90px}"
        ".card{display:flex;flex:1;min-width:0;color:#fff;text-decoration:none;"
        "gap:10px;min-height:90px;padding:4px;border-radius:7px}.details{display:block;position:relative;"
        "flex:none;width:40px;height:38px;color:#ddd;text-decoration:none;"
        "border:1px solid #666;border-radius:15px}"
        ".details-icon{display:block;position:absolute;left:10px;top:9px;"
        "width:18px;height:18px;border:1px solid #eee;border-radius:9px}"
        ".details-i-dot,.details-i-stem{display:block;position:absolute;left:7px;width:2px;background:#eee}"
        ".details-i-dot{top:3px;height:2px}.details-i-stem{top:7px;height:6px}"
        ".card:focus,.details:focus{outline:2px solid #fff}"
        /* Keep the skeleton on the wrapper, behind the replaced image. The
           PSP renderer deliberately flattens replaced-element decoration;
           placing the gradient on <img> can therefore cover decoded pixels
           even though CSS painting order would put its background behind
           them. This parent layer needs no animation or repeated raster. */
        ".thumb-wrap{position:relative;width:160px;min-width:0;height:90px;flex:none;"
        "background:#242424 linear-gradient(110deg,#242424 30%,"
        "#383838 48%,#242424 66%);border-radius:7px}"
        ".thumb{display:block;width:100%;height:100%;border-radius:7px;"
        "object-fit:cover}"
        /* The fixed thumbnail and gap already determine the space left for
           text. A zero flex basis avoids an intrinsic pass over every title,
           channel and snippet just to arrive at that same column width. */
        ".info{flex:1;min-width:0}.title{display:-webkit-box;-webkit-box-orient:vertical;"
        "-webkit-line-clamp:2;font-size:15px;line-height:1.25;"
        "font-weight:bold;margin:1px 0 5px;max-height:38px;overflow:clip}.meta{font-size:12px;"
        "display:block;line-height:1.35;margin-top:2px}.duration{position:"
        "absolute;right:5px;bottom:4px;color:#eee;background:rgba(0,0,0,.78);"
        "font-size:11px;line-height:1.1;padding:2px 4px;border-radius:3px}"
        ".duration.live{background:#c4302b;color:#fff;font-weight:bold}"
        ".result-row.unplayable{min-height:0}.unplayable .title{color:#888;font-weight:normal}"
        /* The snippet fills the space a 90px thumbnail leaves beside three
           metadata lines, so it is held to a single clipped line. The right
           padding is the ellipsis marker's own width: the marker is placed
           past the content edge when nothing more fits, and without that
           reserve it would be sliced by the clip and collide with the
           scrollbar. */
        ".snippet{display:block;font-size:11px;line-height:1.3;color:#8f8f8f;"
        "margin-top:3px;padding-right:13px;white-space:nowrap;overflow:clip;"
        "text-overflow:ellipsis}"
        ".hero{background:#181818;border-radius:10px;padding:18px;"
        "margin-top:8px}.hero h1{margin:0}.hero p{margin:8px 0 0;line-height:1.4}"
        /* The question and both answers fit the first screen in every
           interface language. */
        ".confirm{padding:12px 14px}.confirm h1{font-size:16px;line-height:1.3}"
        ".hero .confirm-actions{margin-top:12px}.confirm-actions a{margin-right:10px}";
    static const char watch_style[] =
        ".chapters{border:1px solid #555;border-radius:6px;margin:10px 0;padding:8px}"
        ".chapters summary{color:#fff;line-height:24px}"
        ".chapter{display:block;color:#ddd;text-decoration:none;padding:6px 0;border-top:1px solid #444;line-height:20px}"
        ".watch-hero{display:flex;gap:12px;"
        "align-items:flex-start;margin-bottom:4px}.watch-target{display:block;"
        "position:relative;overflow:hidden;background:#222;"
        /* The link reserves the picture's box even when the image is
           missing. A positioned child filling that box can paint a late
           thumbnail without laying out the watch page again. */
        "flex:0 0 48%;max-width:230px;aspect-ratio:16/9;border-radius:8px;"
        "color:#fff;text-decoration:none}.watch-target:focus{outline:2px solid "
        "#fff;outline-offset:2px}.watch{display:block;width:100%;min-width:0;"
        "height:100%;position:absolute;left:0;top:0;object-fit:cover;"
        /* The badge is a painted box, not an inline <svg>: an inline SVG only
           reaches the screen through the image pipeline (discovery, NanoSVG
           parse, rasterise, decoded-image budget), so it vanished on any
           commit where images were capped or off while the glyph above it
           still drew.  Same 50x38 rectangle at radius 12 in #25282b/76% the
           native overlay paints, centred on the same point the 52x40 box
           reserved: left 50%, top 64px. */
        "border-radius:8px}.play-icon{display:block;position:absolute;"
        "left:50%;top:64px;width:50px;height:38px;margin-left:-25px;"
        "margin-top:-19px;border-radius:12px;"
        "background:rgba(37,40,43,.76);z-index:1}.play-glyph{display:block;"
        "position:absolute;left:50%;top:64px;width:52px;height:40px;"
        "margin-left:-26px;margin-top:-20px;line-height:40px;text-align:center;"
        "color:#e4e6e8;font-family:Arial,sans-serif;font-size:22px;"
        "font-weight:normal;z-index:2}"
        ".watch-copy{flex:1;min-width:0}.watch-copy h1{font-size:17px;"
        "line-height:1.25;margin:0 0 5px}.watch-meta{font-size:13px;line-height:16px;color:#ccc;"
        "margin:0}"
        ".watch-actions{position:relative;margin:8px 0 4px}.watch-actions p{margin:6px 0;line-height:36px}"
        ".watch-actions .comments-link{margin:0 6px 4px 0;line-height:18px}"
        ".watch-actions summary{line-height:28px;color:#ddd}";
    static const char action_row_style[] =
        ".watch-action-row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}"
        ".watch-action-row details{display:contents}"
        ".watch-action-row .comments-link{margin:0;white-space:nowrap}"
        ".watch-action-row .icon-action{display:block;flex:none;width:40px;height:36px;padding:7px 9px}";
    /* The account menu and the action icons, shared with channel pages. */
    static const char account_menu_style[] =
        ".watch-account-menu{margin:0;padding:0;border:0;flex:none;width:40px}"
        ".watch-account-menu summary{list-style:none;border:1px solid #666;border-radius:16px}"
        ".watch-account-panel{position:absolute;left:0;top:44px;width:100%;padding:8px;"
        "background:#222;border:1px solid #666;border-radius:6px;z-index:3}";
    static const char icon_style[] =
        ".action-icon{display:block;position:relative;width:20px;height:20px;color:#eee}"
        ".action-vector{display:block;position:absolute;left:0;top:0;width:20px;height:20px}"
        ".action-icon i{display:block;position:absolute}";
    static const char account_icon_style[] =
        ".icon-bell .a{left:4px;top:2px;width:12px;height:13px;border:2px solid #eee;border-radius:6px}"
        ".icon-bell .b{left:2px;top:14px;width:16px;height:2px;background:#eee}"
        ".icon-bell .c{left:8px;top:18px;width:4px;height:2px;background:#eee;border-radius:2px}"
        ".icon-bell-on .a{left:4px;top:2px;width:12px;height:13px;background:#eee;border-radius:6px}"
        ".icon-bell-on .b{left:2px;top:14px;width:16px;height:2px;background:#eee}"
        ".icon-bell-on .c{left:8px;top:18px;width:4px;height:2px;background:#eee;border-radius:2px}"
        ".icon-like .a{left:7px;top:7px;width:12px;height:12px;border:2px solid #eee;border-radius:2px}"
        ".icon-like .b{left:1px;top:8px;width:4px;height:11px;background:#eee}"
        ".icon-like .c{left:8px;top:1px;width:5px;height:9px;border:2px solid #eee;border-radius:2px}"
        ".icon-clock .a{left:1px;top:1px;width:18px;height:18px;border:2px solid #eee;border-radius:10px}"
        ".icon-clock .b{left:9px;top:4px;width:2px;height:7px;background:#eee}"
        ".icon-clock .c{left:9px;top:9px;width:5px;height:2px;background:#eee}"
        ".icon-playlist .a{left:1px;top:3px;width:12px;height:12px;border-top:2px solid #eee;border-bottom:2px solid #eee}"
        ".icon-playlist .b{left:1px;top:8px;width:12px;height:2px;background:#eee}"
        ".icon-playlist .c{left:15px;top:14px;width:6px;height:2px;background:#eee}"
        ".icon-playlist .d{left:17px;top:12px;width:2px;height:6px;background:#eee}";
    static const char download_icon_style[] =
        ".icon-download .a{left:8px;top:1px;width:3px;height:11px;background:#eee}"
        ".icon-download .b{left:5px;top:6px;width:9px;height:9px;border-right:3px solid #eee;border-bottom:3px solid #eee;transform:rotate(45deg)}"
        ".icon-download .c{left:2px;top:16px;width:16px;height:4px;border:2px solid #eee;border-top:0}";
    static const char more_icon_style[] =
        ".icon-more .a,.icon-more .b,.icon-more .c{top:8px;width:4px;height:4px;border-radius:2px;background:#eee}"
        ".icon-more .a{left:1px}.icon-more .b{left:8px}.icon-more .c{left:15px}";
    static const char watch_channel_style[] =
        "#yt-watch-owner{line-height:16px;margin-bottom:2px;overflow-wrap:anywhere}"
        ".watch-actions .watch-account-panel{position:static;flex:0 0 100%;display:flex;flex-wrap:wrap;gap:8px}"
        ".watch-account-panel .comments-link{white-space:normal;overflow-wrap:anywhere}"
        ".channel-avatar{display:inline-block;width:24px;height:24px;border-radius:12px;"
        "vertical-align:middle;margin-right:6px;background:#333}";
    static const char content_tail[] =
        ".playlist-heading{display:flex;align-items:center;gap:10px;margin:0 0 12px}"
        ".playlist-heading h1{flex:1;min-width:0;margin:0;font-size:16px;line-height:20px}"
        ".playlist-heading .comments-link{flex:none}"
        "p.watch-status{font-size:12px;line-height:16px;color:#aaa;min-height:16px;margin:2px 0}"
        ".description{background:#1d1d1d;border-radius:8px;padding:10px;"
        "line-height:1.45;color:#ddd}.comments-link{display:inline-block;"
        "color:#fff;border:1px solid #666;border-radius:16px;padding:7px 13px;"
        "text-decoration:none}.more{display:block;background:#272727;color:#fff;"
        "border-radius:18px;padding:10px;text-align:center;text-decoration:none;"
        "margin:12px 0}.channel{color:#aaa;text-decoration:none}"
        ".comment{border-top:1px solid #333;"
        "padding:10px 0;line-height:1.4}.comment-author{font-weight:bold}"
        ".comment-meta{color:#aaa;font-size:12px;margin-left:6px}"
        ".comment-text{margin:5px 0}.comment-likes{color:#aaa;font-size:12px}"
        "@media(max-width:380px){.thumb-wrap{width:136px;height:77px}"
        ".filter-fields{display:block}"
        ".card{min-height:77px}.title{font-size:14px}"
        ".watch-hero{display:block}.watch-target{max-width:none}"
        ".watch-copy{margin-top:10px}}";
    static const char compact_style[] =
        ".compact-results main{padding-top:7px}"
        ".compact-results h1{font-size:15px;margin:3px 0 7px}"
        ".compact-results .result-row{min-height:60px;margin-bottom:3px;gap:6px}"
        ".compact-results .card{min-height:60px;padding:2px 4px;gap:8px;align-items:center}"
        ".compact-results .thumb-wrap{width:106px;height:60px}"
        ".compact-results .thumb{border-radius:5px}"
        ".compact-results .title{font-size:13px;line-height:1.2;"
        "margin:0 0 2px;max-height:32px;overflow:clip}"
        ".compact-results .meta{font-size:11px;line-height:1.2;margin-top:1px}"
        ".compact-results .snippet{display:none}";
    static const char style_end[] = "</style></head><body";
    static const char header[] =
        "><header><div class=top>"
        "<a class=brand href=\"https://www.youtube.com/\">"
        "YouTube</a>";
    static const char search_form[] =
        "<form action=\"https://www.youtube.com/results\" method=get>"
        /* Its own text decides its direction: this page stays left to right
           in every language, which would put the "YouTube" of an Arabic
           placeholder on the wrong side of the words around it. */
        "<input id=yt-search name=search_query type=search dir=auto"
        " aria-label=\"{{Search YouTube}}\""
        " placeholder=\"{{Search YouTube}}\" value=\"";
    html->compact = compact_results;
    return lite_html_wrapped(html, prefix, page_title, style)
        && (!signed_in || youtube_lite_html_text(html, account_header_style))
        && youtube_lite_html_text(html, header_tail)
        && (!filter_url || youtube_lite_html_text(html, filters_style))
        && youtube_lite_html_text(html, form_style)
        && youtube_lite_html_text(html, content_style)
        && (page != LITE_PAGE_WATCH || youtube_lite_html_text(html, watch_style))
        && youtube_lite_html_text(html, content_tail)
        && (page != LITE_PAGE_WATCH || youtube_lite_html_text(html, action_row_style))
        && ((page != LITE_PAGE_WATCH && !(page == LITE_PAGE_CHANNEL && signed_in))
            || (youtube_lite_html_text(html, account_menu_style)
                && youtube_lite_html_text(html, icon_style)
                && (!signed_in || youtube_lite_html_text(html, account_icon_style))
                && (page != LITE_PAGE_WATCH || youtube_lite_html_text(html, download_icon_style))
                && youtube_lite_html_text(html, more_icon_style)))
        && (page != LITE_PAGE_WATCH || youtube_lite_html_text(html, watch_channel_style))
        && (page != LITE_PAGE_CHANNEL || youtube_lite_html_text(html,
            ".channel-banner{display:block;width:100%;height:76px;border-radius:8px;margin-bottom:8px}"
            ".channel-id{display:flex;align-items:center;gap:10px}"
            ".channel-avatar{flex:none;width:48px;height:48px;border-radius:24px}"
            ".channel-names{flex:1;min-width:0}"
            ".channel-id h1{margin:0;font-size:17px}.channel-id .hint{margin:2px 0 0}"
            ".channel-about{display:block;color:#aaa;font-size:12px;margin:6px 0;text-decoration:none}"
            ".channel-about:focus{outline:2px solid #fff;outline-offset:1px}"
            ".channel-links{list-style:none;margin:0 0 8px;padding:0}"
            ".channel-links li{margin:0 0 8px;line-height:1.35;overflow-wrap:anywhere}"
            ".channel-links a{color:#3ea6ff;text-decoration:none}"
            ".channel-tabs{margin:8px 0}.channel-tabs .on{background:#f1f1f1;color:#0f0f0f}"
            ".see-all{white-space:nowrap;overflow:clip;text-overflow:ellipsis;padding:10px 16px}"))
        && (page != LITE_PAGE_CHANNEL || !signed_in || youtube_lite_html_text(html,
                ".channel-actions{display:flex;flex:none;gap:6px;position:relative}"
                ".channel-actions .icon-action{display:block;width:40px;height:36px;padding:7px 9px;margin:0}"
                ".channel-actions .watch-account-panel{left:auto;right:0;width:200px;top:42px}"
                ".channel-id .watch-status{font-size:12px;line-height:16px;color:#aaa;min-height:16px;margin:0}"))
        && (!compact_results || youtube_lite_html_text(html, compact_style))
        && (tilefinch_ui_translation_bound_language() == TILEFINCH_UI_LANGUAGE_ENGLISH
            || youtube_lite_html_text(html,
                "input{width:calc(100% - 116px)}button{width:110px;font-size:13px;padding:0 8px}"
                ".top{gap:6px}.account{padding:4px}.feed-home h1{padding-right:170px}"
                ".feed-home .feed-refresh.corner{width:160px;text-align:right}"))
        && (!filter_url || tilefinch_ui_translation_bound_language() == TILEFINCH_UI_LANGUAGE_ENGLISH
            || youtube_lite_html_text(html, ".search-line input{width:calc(100% - 160px)}.search-filters summary{right:116px}"))
        && (!tilefinch_ui_language_right_to_left(
                tilefinch_ui_translation_bound_language())
            || youtube_lite_html_text(html,
                ".account,.account-panel,.feed-status,.feed-refresh,.hint,h1,h2,button{direction:rtl}"))
        && youtube_lite_html_text(html, style_end)
        && (!compact_results
            || youtube_lite_html_text(html, " class=compact-results"))
        && youtube_lite_html_text(html, header)
        && youtube_lite_html_ui_markup(html, signed_in
            ? "<details id=yt-account-menu class=account-menu><summary id=yt-account-action class=account>{{Account}}</summary><section id=yt-account-panel class=account-panel><h2>{{YouTube account}}</h2><a href=\"https://www.youtube.com/feed/recommended\">{{Recommendations}}</a><a href=\"https://www.youtube.com/feed/subscriptions\">{{Subscriptions}}</a><a href=\"https://www.youtube.com/playlist?list=WL\">{{Watch Later}}</a><a href=\"https://www.youtube.com/feed/history\">{{History}}</a><a href=\"https://www.youtube.com/feed/playlists\">{{Playlists}}</a><a id=yt-channel-picker-open href=\""
            : "<a id=yt-account-action class=account href=\"" YOUTUBE_LITE_SIGNIN_HTML_URL "\">{{Sign in}}</a>")
        && (!signed_in || (youtube_lite_html_text(html, html->channel_switching
            ? YOUTUBE_LITE_CHANNELS_URL : YOUTUBE_LITE_ACCOUNT_CHOOSER_URL)
            && youtube_lite_html_ui_markup(html, "\">{{Switch account}}</a><a id=yt-signout-open href=\"" YOUTUBE_LITE_SIGNOUT_CONFIRM_URL "\">{{Sign out}}</a><p>{{Select Account again to close.}}</p></section></details>")))
        && youtube_lite_html_ui_markup(html,
            "<a class=account href=\"https://www.youtube.com/feed/subscriptions\">{{Subscriptions}}</a>")
        && youtube_lite_html_text(html, filter_url ? "</div><div class=search-line>" : "</div>")
        && youtube_lite_html_ui_markup(html, search_form)
        && youtube_lite_html_escape(html, query)
        /* Close the value attribute before autofocus. A quote glued to the
           attribute name parses as part of the name (`autofocus"`), so the
           engine's autofocus lookup would never see it. */
        && youtube_lite_html_text(html, "\"")
        && (!search_autofocus || youtube_lite_html_text(html, " autofocus"))
        && youtube_lite_html_text(html, ">")
        && youtube_lite_html_ui_markup(html, "<button type=submit>{{Search}}</button></form>")
        && (!filter_url || (lite_html_search_filters(html, filter_url, query)
            && youtube_lite_html_text(html, "</div>")))
        && youtube_lite_html_text(html, "</header>")
        && youtube_lite_html_text(html, search_autofocus ? "<main class=feed-home>" : "<main>");
}

/* A playlist entry that cannot be played: YouTube's own title for it
   ("[Private video]"), dimmed, with no link, thumbnail or player. */
static bool lite_html_unplayable_row(YoutubeLiteHtml *html,
                                     const YoutubeLiteVideo *video)
{
    return lite_html_wrapped(html, "<div class=\"result-row unplayable\"><span class=info><span class=title>",
            video->title, "</span></span></div>");
}

/* A playlist row's accessible name, which the PSP hint bar shows on focus:
   "Play from here: <title>". The bar's label holds 63 bytes, so a longer
   title is cut on a character boundary and marked with "...", which the
   bar's font draws (it has no single-glyph ellipsis). */
static bool lite_html_queue_label(YoutubeLiteHtml *html, const char *title)
{
    enum { LABEL_BYTES = 63u, MARKER_BYTES = 3u };
    const char *action = tilefinch_ui_logical_text("Play from here");
    size_t used = strlen(action) + 2u;
    if (title[0] == '\0' || used + MARKER_BYTES + 8u > LABEL_BYTES)
        return youtube_lite_html_escape(html, action);
    size_t length = strlen(title);
    bool cut = length > LABEL_BYTES - used;
    if (cut) {
        length = tilefinch_utf8_complete_prefix(title, LABEL_BYTES - used - MARKER_BYTES);
        while (length > 0 && ((unsigned char) title[length - 1u] <= ' '
               || strchr(".,;:", title[length - 1u]) != NULL)) length--;
    }
    return youtube_lite_html_escape(html, action) && youtube_lite_html_text(html, ": ")
        && youtube_lite_html_escape_bytes(html, title, length)
        && (!cut || youtube_lite_html_text(html, "..."));
}

/* A card's picture. Compact shows it at 106x60, where YouTube's smallest,
   120x90 with black bars above and below, looks the same as the 320x180 one
   and has a fifth of its pixels; object-fit crops the bars away. */
static bool lite_html_thumbnail(YoutubeLiteHtml *html, const char *video_id)
{
    return youtube_lite_html_format(
        html, "<img class=thumb src=\"https://i.ytimg.com/vi/%s/%sdefault.jpg\" "
              "width=160 height=90 loading=lazy alt=\"\">",
        video_id, html->compact ? "" : "mq");
}

static bool lite_html_video(YoutubeLiteHtml *html,
                            const YoutubeLiteVideo *video,
                            bool autofocus, const char *search_query,
                            size_t queue_index, bool stable_search_focus)
{
    char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    bool retain_query = search_query != NULL && search_query[0] != '\0';
    if (retain_query
        && !youtube_lite_url_encode(
            search_query, encoded_query, sizeof(encoded_query))) {
        return false;
    }
    if (!youtube_lite_html_format(
            html, "<div class=result-row><a class=card%s%s href=\""
                  "https://www.youtube.com/watch?v=%s",
            autofocus ? " autofocus" : "",
            /* A scheduled broadcast has nothing to play yet: the card
               opens its page rather than the player. */
            video->broadcast == YOUTUBE_LITE_BROADCAST_UPCOMING
                ? "" : " data-tilefinch-provider-media", video->id)
        || (video->resume_seconds != 0u
            && !youtube_lite_html_format(html, "&amp;t=%u", video->resume_seconds))
        || (queue_index != SIZE_MAX
            && (!youtube_lite_html_format(html, "&amp;tilefinch_queue=%zu\" aria-label=\"", queue_index)
                || !lite_html_queue_label(html, video->title)))
        || !youtube_lite_html_text(html, "\"")
        || (queue_index == SIZE_MAX && video->broadcast != YOUTUBE_LITE_BROADCAST_UPCOMING
            && !youtube_lite_html_ui_markup(html, " aria-label=\"{{Play}}\""))
        || (stable_search_focus && !youtube_lite_html_format(html, " id=yt-result-card-%s", video->id))
        || !youtube_lite_html_text(html, "><span class=thumb-wrap>")
        || !lite_html_thumbnail(html, video->id)
        || (video->has_progress && !lite_html_ui_format(html,
            "<span class=watch-progress aria-label=\"%u {{percent watched}}\"><span class=watch-progress-fill style=\"width:%u%%\"></span></span>",
            video->progress_percent, video->progress_percent))
        || (video->duration[0] != '\0'
            && !lite_html_wrapped(html,
                    video->broadcast == YOUTUBE_LITE_BROADCAST_LIVE
                        ? "<span class=\"duration live\">"
                        : "<span class=duration>",
                    video->duration, "</span>"))
        || (video->duration[0] == '\0'
            && video->broadcast == YOUTUBE_LITE_BROADCAST_LIVE
            && !youtube_lite_html_ui_markup(
                html, "<span class=\"duration live\">{{LIVE}}</span>"))
        || !lite_html_wrapped(html, "</span><span class=info><span class=title>",
                video->title, "</span>")) return false;
    if (video->channel[0] != '\0') {
        /* A result is one semantic link. Nesting a channel anchor inside the
           card anchor is invalid HTML; parser repair split each result into
           several focus targets and made spatial navigation and scrolling do
           redundant work. */
        if (!lite_html_wrapped(html, "<span class=\"meta channel\">", video->channel, "</span>")) {
            return false;
        }
    }
    if (video->views[0] != '\0' || video->published[0] != '\0') {
        if (!lite_html_wrapped(html, "<span class=meta>", video->views,
                video->views[0] && video->published[0] ? " &middot; " : "")
            || !youtube_lite_html_escape(html, video->published)
            || !youtube_lite_html_text(html, "</span>")) return false;
    }
    if (video->snippet[0] != '\0'
        && (!lite_html_wrapped(html, "<span class=snippet>", video->snippet, "</span>"))) return false;
    if (!youtube_lite_html_text(
            html, "</span></a><a class=details href=\""
                  "https://www.youtube.com/watch?v=")
        || !youtube_lite_html_escape(html, video->id)
        || (video->resume_seconds != 0u
            && !youtube_lite_html_format(html, "&amp;t=%u", video->resume_seconds))
        || (retain_query
            && (!youtube_lite_html_text(html, "&amp;search_query=")
                || !youtube_lite_html_text(html, encoded_query)))
        || !youtube_lite_html_text(html, "\"")
        || (stable_search_focus && !youtube_lite_html_format(html, " id=yt-result-details-%s", video->id))
        || !youtube_lite_html_ui_markup(
            html, " aria-label=\"{{Open video details}}\"><span class=details-icon aria-hidden=true><span class=details-i-dot></span><span class=details-i-stem></span></span></a></div>")) {
        return false;
    }
    return true;
}

#include "youtube_library.inc"
#include "youtube_navigation.inc"
#include "youtube_related.inc"

static bool lite_html_multiline(YoutubeLiteHtml *html, const char *text)
{
    const char *at = text;
    const char *line = text;
    while (*at != '\0') {
        if (*at == '\r' || *at == '\n') {
            if (!youtube_lite_html_escape_bytes(
                    html, line, (size_t) (at - line)))
                return false;
            if (*at == '\r' && at[1] == '\n') at++;
            if (!youtube_lite_html_text(html, "<br>")) return false;
            line = at + 1;
        }
        at++;
    }
    if (at != line
        && !youtube_lite_html_escape_bytes(
            html, line, (size_t) (at - line))) return false;
    return true;
}

/* Only format the raw decimal fallback. Work on the digits in place:
   counts can exceed a PSP unsigned long. A language's first power of
   ten and stride give 3/6/9, 4/8 or 3/5/7 without floating point. */
static void lite_compact_views(char *views, unsigned language)
{
    static const struct {
        unsigned char first, stride;
        char decimal;
        const char *one, *suffix[4];
    } formats[] = {
        [TILEFINCH_UI_LANGUAGE_ENGLISH] = {3,3,'.'," view",
            {" views", "K views", "M views", "B views"}},
        [TILEFINCH_UI_LANGUAGE_SPANISH] = {3,3,','," vista",
            {" vistas", " mil vistas", " M de vistas", " mil M de vistas"}},
        [TILEFINCH_UI_LANGUAGE_FRENCH] = {3,3,','," vue",
            {" vues", " k vues", " M de vues", " Md de vues"}},
        [TILEFINCH_UI_LANGUAGE_GERMAN] = {3,3,','," Aufruf",
            {" Aufrufe", " Tsd. Aufrufe", " Mio. Aufrufe", " Mrd. Aufrufe"}},
        [TILEFINCH_UI_LANGUAGE_JAPANESE] = {4,4,'.',NULL,
            {"回視聴", "万回視聴", "億回視聴"}},
        [TILEFINCH_UI_LANGUAGE_RUSSIAN] = {3,3,',',NULL,
            {" просм.", " тыс. просм.", " млн просм.", " млрд просм."}},
        [TILEFINCH_UI_LANGUAGE_UKRAINIAN] = {3,3,',',NULL,
            {" перегл.", " тис. перегл.", " млн перегл.", " млрд перегл."}},
        [TILEFINCH_UI_LANGUAGE_CHINESE_SIMPLIFIED] = {4,4,'.',NULL,
            {"次观看", "万次观看", "亿次观看"}},
        [TILEFINCH_UI_LANGUAGE_KOREAN] = {4,4,'.',NULL,
            {"회", "만회", "억회"}},
        [TILEFINCH_UI_LANGUAGE_HINDI] = {3,2,'.',NULL,
            {" बार देखा गया", " हज़ार बार देखा गया", " लाख बार देखा गया", " करोड़ बार देखा गया"}},
        [TILEFINCH_UI_LANGUAGE_ARABIC] = {3,3,'.',NULL,
            {" مشاهدة", " ألف مشاهدة", " مليون مشاهدة", " مليار مشاهدة"}},
        [TILEFINCH_UI_LANGUAGE_PORTUGUESE] = {3,3,','," visualização",
            {" visualizações", " mil visualizações", " mi de visualizações", " bi de visualizações"}},
        [TILEFINCH_UI_LANGUAGE_BENGALI] = {3,2,'.',NULL,
            {" ভিউ", " হাজার ভিউ", " লাখ ভিউ", " কোটি ভিউ"}},
        [TILEFINCH_UI_LANGUAGE_ASSAMESE] = {3,2,'.',NULL,
            {" দৰ্শন", " হাজাৰ দৰ্শন", " লাখ দৰ্শন", " কোটি দৰ্শন"}},
        [TILEFINCH_UI_LANGUAGE_HEBREW] = {3,3,'.'," צפייה",
            {" צפיות", " אלף צפיות", " מיליון צפיות", " מיליארד צפיות"}},
        [LITE_ITALIAN] = {3,3,','," visualizzazione",
            {" visualizzazioni", " mila visualizzazioni", " Mln di visualizzazioni", " Mld di visualizzazioni"}},
        [LITE_DUTCH] = {3,3,','," weergave",
            {" weergaven", "K weergaven", " mln. weergaven", " mld. weergaven"}},
        [LITE_CHINESE_TRADITIONAL] = {4,4,'.',NULL,
            {"次觀看", "萬次觀看", "億次觀看"}}
    };
    _Static_assert(sizeof(formats) / sizeof(*formats) == LITE_LANGUAGE_COUNT,
                   "add a view count format for new metadata languages");
    size_t n = strlen(views);
    if (!n || n > 20 || strspn(views, "0123456789") != n) return;
    size_t unit = 0, end = n;
    for (size_t exponent = formats[language].first; unit < 3 && exponent < n
         && formats[language].suffix[unit + 1]; exponent += formats[language].stride) {
        end = n - exponent;
        unit++;
    }
    char fraction = views[end];
    if (unit && end == 1 && fraction != '0') {
        views[end++] = formats[language].decimal;
        views[end++] = fraction;
    }
    const char *suffix = n == 1 && views[0] == '1' && formats[language].one
        ? formats[language].one : formats[language].suffix[unit];
    snprintf(views + end, YOUTUBE_LITE_METADATA_LIMIT - end, "%s", suffix);
}

static void lite_watch_details(
    const YoutubeLiteSpan *details, YoutubeLiteWatch *watch, unsigned language)
{
    char channel[YOUTUBE_CHANNEL_ID_CAPACITY] = {0};
    if (youtube_lite_json_key_string(details, "channelId", channel, sizeof(channel))
        && youtube_lite_valid_account_id(channel, true))
        memcpy(watch->channel_id, channel, sizeof(channel));
    (void) youtube_lite_json_key_string_truncated(
        details, "title", watch->video.title, sizeof(watch->video.title));
    (void) youtube_lite_json_key_string_truncated(
        details, "author", watch->video.channel,
        sizeof(watch->video.channel));
    if (!watch->localized_views) {
        if (youtube_lite_json_key_string(
            details, "viewCount", watch->video.views,
            sizeof(watch->video.views)))
            lite_compact_views(watch->video.views, language);
    }
    (void) youtube_lite_json_key_string_truncated(
        details, "shortDescription", watch->description,
        sizeof(watch->description));
    char seconds[32] = {0};
    if (youtube_lite_json_key_string(
            details, "lengthSeconds", seconds, sizeof(seconds))) {
        unsigned long total = strtoul(seconds, NULL, 10);
        /* A live broadcast reports a length of 0: show none. */
        if (total != 0u && total <= 604800u) {
            watch->duration_seconds = (unsigned) total;
            lite_clock(watch->video.duration, (unsigned) total);
        }
    }
}

static bool lite_watch_numeric_date(
    const char *source, char *output, size_t output_size)
{
    if (source == NULL || output == NULL || output_size == 0
        || strlen(source) < 10u
        || source[4] != '-' || source[7] != '-') return false;
    if (source[10] != '\0' && source[10] != 'T' && source[10] != 't')
        return false;
    unsigned parts[3] = {0};
    for (size_t i = 0, part = 0; i < 10u; i++) {
        if (i == 4u || i == 7u) {
            part++;
            continue;
        }
        unsigned digit = (unsigned)(source[i] - '0');
        if (digit > 9u) return false;
        parts[part] = parts[part] * 10u + digit;
    }
    unsigned year = parts[0], month = parts[1], day = parts[2];
    static const unsigned char days_per_month[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (year == 0 || month == 0 || month > 12u) return false;
    unsigned maximum_day = days_per_month[month - 1u];
    if (month == 2u
        && (year % 400u == 0u
            || (year % 4u == 0u && year % 100u != 0u))) maximum_day = 29u;
    if (day == 0 || day > maximum_day) return false;
    return youtube_lite_format_date(year, month, day, output, output_size);
}

static void lite_watch_microformat(
    const YoutubeLiteSpan *microformat, YoutubeLiteWatch *watch)
{
    char machine_date[YOUTUBE_LITE_METADATA_LIMIT] = {0};
    (void) youtube_lite_json_key_string(
        microformat, "publishDate", machine_date, sizeof(machine_date));
    if (machine_date[0] == '\0')
        (void) youtube_lite_json_key_string(
            microformat, "uploadDate", machine_date, sizeof(machine_date));
    if (machine_date[0] != '\0' && watch->published[0] == '\0') {
        if (!lite_watch_numeric_date(
                machine_date, watch->published,
                sizeof(watch->published))) {
            snprintf(
                watch->published, sizeof(watch->published), "%s",
                machine_date);
        }
    }
    (void) youtube_lite_json_key_string_truncated(
        microformat, "category", watch->category,
        sizeof(watch->category));
}

static void lite_watch_description_header(
    const YoutubeLiteSpan *renderer, YoutubeLiteWatch *watch)
{
    char display[YOUTUBE_LITE_METADATA_LIMIT] = {0};
    if (youtube_lite_text_runs(
            renderer, "publishDate", display, sizeof(display))) {
        snprintf(
            watch->published, sizeof(watch->published), "%s", display);
    }
    display[0] = '\0';
    if (youtube_lite_text_runs(renderer, "views", display, sizeof(display))) {
        snprintf(
            watch->video.views, sizeof(watch->video.views), "%s", display);
        watch->localized_views = true;
    }
}

static bool lite_parse_comment_renderer(
    const YoutubeLiteSpan *renderer, YoutubeLiteComment *comment)
{
    YoutubeLiteComment parsed = {0};
    (void) youtube_lite_text_runs(
        renderer, "authorText", parsed.author,
        sizeof(parsed.author));
    (void) youtube_lite_text_runs(
        renderer, "contentText", parsed.text,
        sizeof(parsed.text));
    (void) youtube_lite_text_runs(
        renderer, "publishedTimeText", parsed.published,
        sizeof(parsed.published));
    (void) youtube_lite_text_runs(
        renderer, "voteCount", parsed.likes,
        sizeof(parsed.likes));
    if (parsed.text[0] == '\0') return false;
    *comment = parsed;
    return true;
}

static bool lite_next_continuation(
    const char *json, size_t length,
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT])
{
    if (json == NULL || length == 0 || token == NULL) return false;
    YoutubeLiteSpan all = {json, json + length};
    const char *after = all.start;
    bool found = false;
    token[0] = '\0';
    while (after < all.end) {
        YoutubeLiteSpan item;
        if (!youtube_lite_json_key(
                &all, "continuationItemRenderer", after, &item))
            break;
        YoutubeLiteSpan command;
        YoutubeLiteSpan value;
        char candidate[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (youtube_lite_json_key(&item, "continuationCommand", NULL, &command)
            && youtube_lite_json_key(&command, "token", NULL, &value)
            && youtube_lite_json_string(
                value.start, value.end, candidate, sizeof(candidate))) {
            snprintf(token, YOUTUBE_LITE_CONTINUATION_LIMIT, "%s",
                     candidate);
            found = true;
        }
        after = item.end;
    }
    return found;
}

static bool lite_html_comment(YoutubeLiteHtml *html,
                              const YoutubeLiteComment *comment)
{
    if (!youtube_lite_html_text(html, "<article class=comment><div>")
        || (comment->author[0] != '\0'
            && (!lite_html_wrapped(html, "<span class=comment-author>", comment->author, "</span>")))
        || (comment->published[0] != '\0'
            && (!lite_html_wrapped(html, "<span class=comment-meta>", comment->published, "</span>")))
        || !youtube_lite_html_text(html, "</div><p class=comment-text>")
        || !lite_html_multiline(html, comment->text)
        || !youtube_lite_html_text(html, "</p>")) return false;
    /* The catalogs name the action, not the count: "Like: 12" reads as a
       label in every language but English, which has its own phrase. */
    if (comment->likes[0] != '\0') {
        bool english = tilefinch_ui_translation_bound_language() == TILEFINCH_UI_LANGUAGE_ENGLISH;
        if (!youtube_lite_html_ui_markup(html, english
                ? "<div class=comment-likes>" : "<div class=comment-likes>{{Like}}: ")
            || !youtube_lite_html_escape(html, comment->likes)
            || !youtube_lite_html_text(html, english ? " likes</div>" : "</div>")) return false;
    }
    return youtube_lite_html_text(html, "</article>");
}

bool youtube_lite_comments_view_requested(const char *url)
{
    char view[32] = {0};
    return youtube_lite_query_value(url, "tilefinch_view", view, sizeof(view))
        && strcmp(view, "comments") == 0;
}

bool youtube_lite_description_view_requested(const char *url)
{
    char view[32] = {0};
    return youtube_lite_query_value(url, "tilefinch_view", view, sizeof(view))
        && strcmp(view, "description") == 0;
}

static bool lite_compact_results_requested(const char *url)
{
    char layout[16] = {0};
    return youtube_lite_query_value(
               url, "tilefinch_layout", layout, sizeof(layout))
        && strcmp(layout, "compact") == 0;
}

/* Channel banners show unless the page is asked to leave them out. */
static bool lite_channel_banners_requested(const char *url)
{
    char value[8] = {0};
    return !youtube_lite_query_value(url, "tilefinch_banners", value, sizeof(value))
        || strcmp(value, "0") != 0;
}

bool youtube_lite_topics_requested(const char *url)
{
    char value[8] = {0};
    return youtube_lite_query_value(url, "tilefinch_topics", value, sizeof(value))
        && strcmp(value, "1") == 0;
}

bool youtube_lite_navigation_requires_network(const char *url)
{
    /* Exactly the local entry-surface condition used by the loader below.
       Explicit discovery and authentication handoffs still perform I/O. */
    return youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_HOME
        || youtube_lite_topics_requested(url) || youtube_lite_signin_handoff_url(url);
}

bool youtube_lite_signout_confirmation(const char *url)
{
    char value[4] = {0};
    return youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_HOME
        && youtube_lite_query_value(url, "tilefinch_signout", value, sizeof(value))
        && strcmp(value, "1") == 0;
}

/* Home with nothing loaded yet. Signed in, a heading names the page while
   suggestions load; signed out, Home is the header and its search box
   (which holds the initial focus) and nothing else. */
static bool lite_html_home_hero(YoutubeLiteHtml *html, bool signed_in)
{
    return !signed_in || youtube_lite_html_ui_markup(html,
        "<section class=hero><h1>{{Watch YouTube on this device}}</h1></section>");
}

/* The step before Sign out, reached from the Account panel. Cancel holds
   the focus, so a stray X keeps the account; O goes back. Only this page's
   Sign out control is bound to the provider command. */
static bool lite_html_signout_confirm(YoutubeLiteHtml *html)
{
    return youtube_lite_html_ui_markup(html,
        "<section class=\"hero confirm\"><h1>{{Sign out of YouTube and your Google account on this PSP?}}</h1>"
        "<p class=hint>{{Signing in again needs your Google password.}}</p>"
        "<p class=confirm-actions><a id=yt-signout-cancel autofocus class=comments-link"
        " href=\"https://www.youtube.com/\">{{Cancel}}</a> "
        "<a id=yt-signout-action class=comments-link href=\"" YOUTUBE_LITE_FRAGMENT_SIGNOUT "\">"
        "{{Sign out}}</a></p></section>");
}

static bool lite_feed_requested(const char *url)
{
    char value[24] = {0};
    return youtube_lite_query_value(url, "tilefinch_feed", value, sizeof(value))
        && (strcmp(value, "recommended") == 0 || strcmp(value, "subscriptions") == 0);
}

/* On a feed page the link sits in the heading's corner; on Home, where a
   hero box fills that corner, it stays in flow under the status line. */
static bool lite_html_feed_refresh(YoutubeLiteHtml *html, bool corner)
{
    return youtube_lite_html_ui_markup(html, corner
        ? "<a id=yt-feed-refresh class=\"feed-refresh corner\" href=\"" YOUTUBE_LITE_FRAGMENT_REFRESH "\">{{Refresh suggestions}}</a>"
        : "<a id=yt-feed-refresh class=feed-refresh href=\"" YOUTUBE_LITE_FRAGMENT_REFRESH "\">{{Refresh suggestions}}</a>");
}

static bool lite_html_feed_notice(YoutubeLiteHtml *html, bool defer_refresh,
                                  bool signed_in)
{
    /* Public explore topics may still load while signed out, but they are
       not a personalized feed. Do not advertise account suggestions there. */
    if (!signed_in) return true;
    /* One fixed-size native status line: idle updates repaint this line only,
       never relayout or replace the result nodes beneath a selection. */
    return youtube_lite_html_ui_markup(html,
        "<p id=yt-feed-status class=feed-status>{{Suggestions will load in the background.}}</p>")
        && (defer_refresh || lite_html_feed_refresh(html, false));
}

/* These are provider-supplied navigation categories, not fabricated trends.
   Only destinations handled by the lightweight provider are admitted. */
static bool lite_next_topic(YoutubeLiteSpan scope, YoutubeLiteSpan *renderer,
                            YoutubeLiteTopic *topic)
{
    YoutubeLiteSpan navigation = {0}, chip = {0};
    bool have_navigation = youtube_lite_json_key(
        &scope, "navigationItemViewModel", NULL, &navigation);
    bool have_chip = youtube_lite_json_key(
        &scope, "chipCloudChipRenderer", NULL, &chip);
    if (!have_navigation && !have_chip) return false;
    bool is_navigation = have_navigation
        && (!have_chip || navigation.start < chip.start);
    *renderer = is_navigation ? navigation : chip;
    *topic = (YoutubeLiteTopic) {0};
    char destination[256] = {0};
    YoutubeLiteSpan text = {0};
    bool titled = is_navigation
        ? youtube_lite_json_member(renderer, "text", &text)
            && youtube_lite_member_string(&text, "content", topic->title,
                                  sizeof(topic->title), true)
        : youtube_lite_text_runs(renderer, "text", topic->title,
                         sizeof(topic->title));
    if (!titled || topic->title[0] == '\0'
        || !youtube_lite_json_key_string(renderer, "url", destination,
                                 sizeof(destination))) return true;
    char resolved[256];
    if (!tilefinch_url_resolve("https://www.youtube.com/", destination,
                              resolved, sizeof(resolved))) return true;
    YoutubeLiteRoute route = youtube_lite_route(resolved);
    if ((route != YOUTUBE_LITE_ROUTE_SEARCH
         && route != YOUTUBE_LITE_ROUTE_CHANNEL)
        || strlen(resolved) >= sizeof(topic->url)) return true;
    snprintf(topic->url, sizeof(topic->url), "%s", resolved);
    return true;
}

static void lite_topic_append(YoutubeLiteTopic topics[YOUTUBE_LITE_MAXIMUM_TOPICS],
                              size_t *count, const YoutubeLiteTopic *topic)
{
    if (topic->url[0] == '\0' || *count >= YOUTUBE_LITE_MAXIMUM_TOPICS) return;
    for (size_t at = 0; at < *count; at++)
        if (strcmp(topics[at].url, topic->url) == 0) return;
    topics[(*count)++] = *topic;
}

static bool lite_html_topics(YoutubeLiteHtml *html,
                             const YoutubeLiteTopic *topics, size_t count)
{
    if (count == 0) return youtube_lite_html_ui_markup(html,
        "<p class=hint>{{Explore topics are unavailable. Search above to find videos.}}</p>");
    if (!youtube_lite_html_ui_markup(html, "<h2>{{Explore YouTube}}</h2><section>")) return false;
    for (size_t at = 0; at < count; at++) {
        if (!lite_html_wrapped(html, "<p><a class=more href=\"", topics[at].url, "\">")
            || !youtube_lite_html_escape(html, topics[at].title)
            || !youtube_lite_html_text(html, "</a></p>")) return false;
    }
    return youtube_lite_html_text(html, "</section>");
}

static bool lite_html_search_intro(YoutubeLiteHtml *html, size_t result_count)
{
    return result_count != 0 || youtube_lite_html_ui_markup(
        html, "<p class=empty>{{No videos found. Try another search.}}</p>");
}

static bool lite_search_continuation_base(
    const char *url, const char *query, char *base, size_t base_size)
{
    char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
    char suffix[96];
    if (!youtube_lite_url_encode(query, encoded_query, sizeof(encoded_query))
        || !lite_filter_suffix(url, suffix))
        return false;
    int written = snprintf(
        base, base_size,
        "https://www.youtube.com/results?search_query=%s%s"
        "&tilefinch_token=",
        encoded_query, suffix);
    return written >= 0 && (size_t) written < base_size;
}

static bool lite_html_description_summary(YoutubeLiteHtml *html,
                                          const char *description)
{
    size_t length = strlen(description);
    if (length <= YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT)
        return lite_html_multiline(html, description);
    length = YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT;
    while (length != 0
           && ((unsigned char) description[length] & 0xc0u) == 0x80u)
        length--;
    char summary[YOUTUBE_LITE_DESCRIPTION_SUMMARY_LIMIT + 1];
    memcpy(summary, description, length);
    summary[length] = '\0';
    return lite_html_multiline(html, summary)
        && youtube_lite_html_text(html, "&hellip;");
}

static bool lite_html_watch_intro(
    YoutubeLiteHtml *html, const YoutubeLiteWatch *watch,
    bool autofocus, unsigned resume_seconds, bool signed_in)
{
    bool ok = youtube_lite_html_format(
        html, "<section class=watch-hero><a class=watch-target%s "
              "data-tilefinch-provider-media data-tilefinch-youtube-watch-play "
              "href=\"https://www.youtube.com/watch?v=%s",
        autofocus ? " autofocus" : "", watch->video.id)
        && (resume_seconds == 0u || youtube_lite_html_format(html, "&amp;t=%u", resume_seconds))
        && lite_html_ui_format(html,
              "\" aria-label=\"{{Play video}}\"><span class=play-icon aria-hidden=true></span><span class=play-glyph aria-hidden=true>&#9658;</span><img class=watch src=\"https://i.ytimg.com/vi/%s/hqdefault.jpg\" loading=lazy alt=\"\">",
              watch->video.id)
        && (!watch->video.duration[0] || youtube_lite_html_format(html,
            "<span class=duration>%s</span>", watch->video.duration))
        && lite_html_wrapped(html, "</a><div class=watch-copy><h1>",
                watch->video.title, "</h1>")
        && lite_html_watch_owner(html, watch)
        && youtube_lite_html_text(html, "<p class=watch-meta>")
        && youtube_lite_html_escape(html, watch->video.views);
    if (ok && watch->published[0] != '\0')
        ok = youtube_lite_html_text(html, watch->video.views[0] ? " &middot; " : "")
            && youtube_lite_html_escape(html, watch->published);
    if (ok && watch->category[0])
        ok = ((!watch->video.views[0] && !watch->published[0]) || youtube_lite_html_text(html, "<br>"))
            && youtube_lite_html_escape(html, watch->category);
    ok = ok && youtube_lite_html_text(html, "</p></div></section><section id=yt-watch-actions class=watch-actions>"
        "<div class=watch-action-row>");
    if (ok && signed_in) {
        ok = (watch->channel_id[0] == '\0'
                || lite_html_account_action(html, YOUTUBE_LITE_ACTION_SUBSCRIBE,
                    watch->channel_id, "", "Subscribe", "yt-subscribe-action", "bell"))
            && youtube_lite_html_text(html, "<a id=yt-like-action class=\"comments-link icon-action\" href=\"" YOUTUBE_LITE_FRAGMENT_LIKE "\" ")
            && lite_html_action_content(html, "Like", "like") && youtube_lite_html_text(html, "</a>")
            && lite_html_account_action(html, YOUTUBE_LITE_ACTION_PLAYLIST_ADD,
                "WL", watch->video.id, "Watch Later", "yt-watch-later-add", "clock")
            && youtube_lite_html_format(html,
                "<a id=yt-playlist-save class=\"comments-link icon-action\" href=\"https://www.youtube.com/feed/playlists?tilefinch_save=%s\" ", watch->video.id)
            && lite_html_action_content(html, "Save to playlist", "playlist") && youtube_lite_html_text(html, "</a>");
    }
    /* Signed out, the account actions are absent; the header's Sign in is
       the one way to them. */
    ok = ok && youtube_lite_html_format(html,
        "<a id=yt-offline-save class=\"comments-link icon-action\" href=\"https://tilefinch.local/offline/youtube?id=%s\" ", watch->video.id)
        && lite_html_action_content(html, "Save video offline", "download") && youtube_lite_html_text(html, "</a>");
    if (ok && (signed_in || lite_watch_channel_link(watch)[0])) {
        /* The response does not always expose current membership/rating.
           Keep explicit removal available without presenting contradictory
           primary actions or guessing a user's account state. */
        ok = youtube_lite_html_ui_markup(html,
            "<details id=yt-watch-account class=watch-account-menu><summary data-yt-popup=1 class=icon-action ")
            && lite_html_action_content(html, "Select an action.", "more")
            && youtube_lite_html_text(html, "</summary><div class=watch-account-panel>")
            && lite_html_watch_channel(html, watch);
        if (ok && signed_in)
            ok = (watch->channel_id[0] == '\0'
                || lite_html_account_action(html, YOUTUBE_LITE_ACTION_UNSUBSCRIBE,
                    watch->channel_id, "", "Unsubscribe", "yt-unsubscribe-action", NULL))
            && youtube_lite_html_ui_markup(html, "<a id=yt-unlike-action class=comments-link href=\"" YOUTUBE_LITE_FRAGMENT_UNLIKE "\">{{Unlike}}</a> ")
            && lite_html_account_action(html, YOUTUBE_LITE_ACTION_PLAYLIST_REMOVE,
                "WL", watch->video.id, "Remove from Watch Later", "yt-watch-later-remove", NULL);
        ok = ok && youtube_lite_html_text(html, "</div></details>");
    }
    return ok && youtube_lite_html_text(html, "</div>")
        && (!signed_in || youtube_lite_html_text(html, "<p id=yt-like-status class=watch-status>&nbsp;</p><p id=yt-library-status class=watch-status>&nbsp;</p>"))
        && youtube_lite_html_text(html, "</section>")
        && lite_html_chapters(html, watch);
}

static void lite_resume_suffix(const char *url, char suffix[32])
{
    uint64_t seconds = youtube_watch_url_start_time_us(url) / UINT64_C(1000000);
    suffix[0] = '\0';
    if (seconds != 0)
        snprintf(suffix, 32, "&amp;t=%u", (unsigned) seconds);
}

static bool lite_build_library_sync(Budget *budget, const char *url,
    const char *source, size_t length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document);
static bool lite_build_work_sync(Budget *budget, const char *url,
    const char *source, size_t source_length, const char *supplemental,
    size_t supplemental_length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document,
    char *error, size_t error_size);

bool youtube_lite_build_document_with_comments_decoded(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments_source,
    size_t comments_length, YoutubeLiteDocument *document,
    char *error, size_t error_size,
    const char *prepared_decoded, size_t prepared_decoded_length,
    bool signed_in, bool channel_switching)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    char canonical[TILEFINCH_URL_SERIALIZED_LIMIT];
    url = youtube_lite_canonical_url(url, canonical, sizeof(canonical));
    YoutubeLiteRoute route =
        url == NULL ? YOUTUBE_LITE_ROUTE_NONE : youtube_lite_route(url);
    bool direct_search_continuation =
        route != YOUTUBE_LITE_ROUTE_WATCH && route != YOUTUBE_LITE_ROUTE_HOME
        && comments_source != NULL && comments_length != 0;
    if (budget == NULL || url == NULL || document == NULL
        || (source_length != 0 && source == NULL)
        || (route != YOUTUBE_LITE_ROUTE_HOME && route != YOUTUBE_LITE_ROUTE_HISTORY
            && !direct_search_continuation && (source == NULL || source_length == 0))
        || source_length > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || comments_length > LITE_SUPPLEMENTAL_LIMIT(route)
        || (comments_length != 0 && comments_source == NULL)) {
        youtube_error(error, error_size, "invalid bounded YouTube page data");
        return false;
    }
    if (route == YOUTUBE_LITE_ROUTE_NONE) {
        youtube_error(error, error_size, "unsupported YouTube lite route");
        return false;
    }
    *document = (YoutubeLiteDocument) {.budget = budget, .route = route};
    if (route == YOUTUBE_LITE_ROUTE_PLAYLISTS || route == YOUTUBE_LITE_ROUTE_PLAYLIST
        || route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_library_sync(budget, url, source, source_length,
            direct_search_continuation ? comments_source : prepared_decoded,
            direct_search_continuation ? comments_length : prepared_decoded_length,
            signed_in, channel_switching, document);
    /* Watch, history and search pages have only the cooperative builder,
       the one browser loads use (search slices a response's entries into
       pages; review 1109 pass 2, YT-03). */
    if (route == YOUTUBE_LITE_ROUTE_WATCH || route == YOUTUBE_LITE_ROUTE_HISTORY
        || route == YOUTUBE_LITE_ROUTE_SEARCH)
        return lite_build_work_sync(budget, url, source, source_length,
            comments_source, comments_length, prepared_decoded,
            prepared_decoded_length, signed_in, channel_switching, document, error, error_size);
    /* The only payload this local shell consumes is Home's optional
       topics. The account picker is session-bound and its rows are built
       separately by lite_channels_document, never by parsing videos. */
    size_t display_count = 0, decoded_length = 0;
    const char *decoded = NULL;
    bool topics_requested = route == YOUTUBE_LITE_ROUTE_HOME && youtube_lite_topics_requested(url);
    if (topics_requested) {
        decoded_length = prepared_decoded_length;
        decoded = prepared_decoded ? prepared_decoded :
            youtube_lite_initial_data(budget, source, source_length, &decoded_length);
    }
    char query[YOUTUBE_LITE_QUERY_LIMIT] = {0};
    youtube_lite_search_query(url, query);
    bool compact_results = lite_compact_results_requested(url);
    /* Search, including continuations, returned through the cooperative
       builder above. Do not duplicate its filters and paging controls. */
    YoutubeLiteHtml html = {.budget = budget, .channel_switching = channel_switching};
    bool confirm = signed_in && youtube_lite_signout_confirmation(url);
    bool ok = youtube_lite_html_header(
        &html, query, "YouTube", route == YOUTUBE_LITE_ROUTE_HOME && !confirm,
        compact_results, signed_in, LITE_PAGE_PLAIN, NULL);
    if (ok && confirm) {
        ok = lite_html_signout_confirm(&html);
    } else if (ok && route == YOUTUBE_LITE_ROUTE_HOME) {
        YoutubeLiteTopic topics[YOUTUBE_LITE_MAXIMUM_TOPICS] = {0};
        size_t count = 0;
        if (topics_requested) {
            YoutubeLiteSpan scope = {
                decoded, decoded == NULL ? NULL : decoded + decoded_length
            };
            YoutubeLiteSpan renderer;
            YoutubeLiteTopic topic;
            for (size_t walked = 0; decoded != NULL && walked < 256u
                 && count < YOUTUBE_LITE_MAXIMUM_TOPICS
                 && lite_next_topic(scope, &renderer, &topic); walked++) {
                lite_topic_append(topics, &count, &topic);
                scope.start = renderer.end;
            }
            display_count = count;
        }
        ok = (count != 0 || lite_html_home_hero(&html, signed_in))
            && lite_html_feed_notice(&html, false, signed_in
                || strcmp(url, "https://www.youtube.com/?tilefinch_signin=1") == 0)
            && (!topics_requested || lite_html_topics(&html, topics, count));
    }
    ok = ok && youtube_lite_html_text(&html, "</main></body></html>");
    if (decoded != prepared_decoded) budget_free(budget, (void *) decoded);
    if (!ok || html.failed || html.data == NULL) {
        budget_free(budget, html.data);
        youtube_error(error, error_size,
                   "YouTube lite HTML exceeded its memory bound");
        return false;
    }
    document->html = html.data;
    document->html_length = html.length;
    document->source_bytes = source_length + comments_length;
    document->result_count = display_count;
    return true;
}

bool youtube_lite_build_document_with_comments(
    Budget *budget, const char *url, const char *source,
    size_t source_length, const char *comments_source,
    size_t comments_length, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    return youtube_lite_build_document_with_comments_decoded(
        budget, url, source, source_length, comments_source,
        comments_length, document, error, error_size, NULL, 0, false, false);
}

bool youtube_lite_home_rebuild_header(Budget *budget, bool signed_in, bool compact,
    bool channel_switching,
    const char *body_markup, size_t body_length, YoutubeLiteDocument *document)
{
    if (body_markup == NULL || body_length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES
        || memchr(body_markup, '\0', body_length + 1u) != body_markup + body_length)
        return false;
    const char *main = strstr(body_markup, "<main");
    const char *end = main == NULL ? NULL : strstr(main, "</main>");
    if (main == NULL || end == NULL) return false;
    if (!youtube_lite_build_document_with_comments_decoded(budget,
        compact ? "https://www.youtube.com/?tilefinch_signin=1&tilefinch_layout=compact"
            : "https://www.youtube.com/?tilefinch_signin=1", NULL, 0, NULL, 0,
        document, NULL, 0, NULL, 0, signed_in, channel_switching)) return false;
    char *target = strstr(document->html, "<main");
    if (target == NULL) { youtube_lite_document_destroy(document); return false; }
    size_t prefix = (size_t) (target - document->html);
    size_t length = (size_t) (end + 7 - main);
    static const char tail[] = "</body></html>";
    if (prefix > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - sizeof(tail)
        || length > YOUTUBE_LITE_MAXIMUM_HTML_BYTES - prefix - sizeof(tail)) {
        youtube_lite_document_destroy(document); return false;
    }
    char *html = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, prefix + length + sizeof(tail));
    if (html == NULL) { youtube_lite_document_destroy(document); return false; }
    memcpy(html, document->html, prefix);
    memcpy(html + prefix, main, length);
    memcpy(html + prefix + length, tail, sizeof(tail));
    budget_free(budget, document->html);
    document->html = html;
    document->html_length = prefix + length + sizeof(tail) - 1;
    return true;
}

bool youtube_lite_build_document(
    Budget *budget, const char *url, const char *source,
    size_t source_length, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    return youtube_lite_build_document_with_comments(
        budget, url, source, source_length, NULL, 0,
        document, error, error_size);
}

YoutubeLiteSpan youtube_lite_build_window(
    const char *data, size_t length, size_t offset)
{
    if (offset > length) offset = length;
    size_t remaining = length - offset;
    size_t window = YOUTUBE_LITE_BUILD_SCAN_BYTES
                  + YOUTUBE_LITE_BUILD_OBJECT_BYTES;
    if (window > remaining) window = remaining;
    return (YoutubeLiteSpan) {
        data + offset, data + offset + window
    };
}

/* Every move of the build's scan cursor goes through here, so that
   walked_bytes counts each forward step, however many happen in a pump. */
static void lite_build_seek(YoutubeLiteBuildWork *work, size_t offset)
{
    if (offset > work->scan_offset)
        work->walked_bytes += offset - work->scan_offset;
    work->scan_offset = offset;
}

static void lite_build_work_fail(YoutubeLiteBuildWork *work)
{
    if (work != NULL) work->phase = YOUTUBE_LITE_BUILD_FAILED;
}

void youtube_lite_build_begin_emission(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_WATCH) {
        if (work->watch.video.id[0] == '\0')
            (void) youtube_watch_url_video_id(
                work->url, work->watch.video.id);
        if (work->watch.video.title[0] == '\0')
            snprintf(
                work->watch.video.title,
                sizeof(work->watch.video.title), "YouTube video");
    }
    lite_build_seek(work, 0);
    work->phase = YOUTUBE_LITE_BUILD_EMIT_HEADER;
}

static void lite_build_after_videos(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        work->phase = YOUTUBE_LITE_BUILD_LIBRARY_METADATA;
    } else if (work->route == YOUTUBE_LITE_ROUTE_WATCH) {
        work->phase = YOUTUBE_LITE_BUILD_WATCH_MARKER;
    } else if (work->comments_requested
               && work->supplemental != NULL
               && work->supplemental_length != 0) {
        work->phase = YOUTUBE_LITE_BUILD_COMMENTS;
    } else {
        youtube_lite_build_begin_emission(work);
    }
}

#include "youtube_channel.inc"

/* A playlist's contents can exceed the object window. Walk its immediate
   metadata in slices instead of requiring the entire list to fit a span. */
static void lite_build_library_metadata_pump(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        lite_build_channel_header_pump(work); return;
    }
    YoutubeLiteSpan window = youtube_lite_build_window(work->decoded, work->decoded_length, work->scan_offset);
    size_t stop = work->decoded_length - work->scan_offset;
    if (stop > YOUTUBE_LITE_BUILD_SCAN_BYTES) stop = YOUTUBE_LITE_BUILD_SCAN_BYTES;
    stop += work->scan_offset;
    for (size_t at = work->scan_offset; at < stop; at++) {
        char byte = work->decoded[at];
        if (work->library_string) {
            if (work->library_escape) work->library_escape = false;
            else if (byte == '\\') work->library_escape = true;
            else if (byte == '"') work->library_string = false;
            continue;
        }
        if (byte == '"') {
            static const char metadata[] = "\"playlistMetadataRenderer\"";
            static const char owner[] = "\"playlistVideoListRenderer\"";
            /* The watch title buffer is otherwise unused on playlist routes.
               Discover the name in the existing sliced metadata walk. */
            if (work->watch.video.title[0] == '\0'
                && sizeof(metadata) - 1u <= work->decoded_length - at
                && memcmp(work->decoded + at, metadata, sizeof(metadata) - 1u) == 0) {
                YoutubeLiteSpan suffix = {work->decoded + at, window.end}, value;
                if (youtube_lite_json_key(&suffix, "playlistMetadataRenderer", NULL, &value))
                    (void) youtube_lite_member_string(&value, "title", work->watch.video.title,
                        sizeof(work->watch.video.title), true);
            } else if (sizeof(owner) - 1u <= work->decoded_length - at
                && memcmp(work->decoded + at, owner, sizeof(owner) - 1u) == 0) {
                const char *value = work->decoded + at + sizeof(owner) - 1u;
                const char *end = window.end;
                while (value < end && isspace((unsigned char) *value)) value++;
                if (value < end && *value++ == ':') {
                    while (value < end && isspace((unsigned char) *value)) value++;
                    if (value < end && *value == '{') {
                        work->library_owner_depth = work->library_depth + 1u;
                        work->library_matches = work->library_editable = false;
                    }
                }
            } else if (work->library_owner_depth != 0u
                && work->library_depth == work->library_owner_depth) {
                char id[YOUTUBE_ACCOUNT_ID_CAPACITY];
                if (youtube_lite_json_key_string_at(work->decoded, work->decoded_length, at + 1u,
                    "playlistId", id, sizeof(id)))
                    work->library_matches = strcmp(id, work->playlist_id) == 0;
                YoutubeLiteSpan suffix = {work->decoded + at, window.end}, value;
                if (window.end - suffix.start >= 12 && memcmp(suffix.start, "\"isEditable\"", 12) == 0
                    && youtube_lite_json_key(&suffix, "isEditable", NULL, &value))
                    work->library_editable = value.end - value.start == 4 && memcmp(value.start, "true", 4) == 0;
            }
            work->library_string = true;
        } else if (byte == '{' || byte == '[') {
            if (++work->library_depth > 48u) { lite_build_work_fail(work); return; }
        } else if (byte == '}' || byte == ']') {
            if (work->library_depth == work->library_owner_depth) {
                work->playlist_editable = work->library_matches && work->library_editable;
                work->library_owner_depth = 0u;
                if (work->playlist_editable && (work->watch.video.title[0]
                    || strcmp(work->playlist_id, "WL") == 0)) {
                    youtube_lite_build_begin_emission(work); return;
                }
            }
            if (work->library_depth != 0u) work->library_depth--;
        }
    }
    lite_build_seek(work, stop);
    if (stop == work->decoded_length) youtube_lite_build_begin_emission(work);
}

static void lite_build_after_chapters(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    if (work->comments_requested
        && work->supplemental != NULL
        && work->supplemental_length != 0) {
        work->phase = YOUTUBE_LITE_BUILD_COMMENTS;
    } else {
        youtube_lite_build_begin_emission(work);
    }
}

void youtube_lite_build_after_watch(YoutubeLiteBuildWork *work)
{
    lite_build_seek(work, 0);
    work->phase = YOUTUBE_LITE_BUILD_WATCH_CHAPTERS;
}

static void lite_build_chapters_pump(YoutubeLiteBuildWork *work)
{
    if (work->decoded == NULL || work->scan_offset >= work->decoded_length
        || work->watch.chapter_count >= YOUTUBE_LITE_MAXIMUM_CHAPTERS) {
        lite_build_after_chapters(work);
        return;
    }
    YoutubeLiteSpan scope = youtube_lite_build_window(work->decoded, work->decoded_length, work->scan_offset);
    const char *after = lite_chapter_next(&work->watch, &scope);
    if (after) lite_build_seek(work, (size_t) (after - work->decoded));
    else if (scope.end == work->decoded + work->decoded_length) lite_build_after_chapters(work);
    else lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
}

YoutubeLiteBuildWork *youtube_lite_build_work_create(
    Budget *budget, const char *url, const char *source,
    size_t source_length, size_t source_bytes, const char *supplemental,
    size_t supplemental_length, const char *decoded,
    size_t decoded_length, bool compact_results, bool parsed_watch,
    char *error, size_t error_size)
{
    YoutubeLiteRoute route =
        url == NULL ? YOUTUBE_LITE_ROUTE_NONE : youtube_lite_route(url);
    bool direct_search_continuation =
        route != YOUTUBE_LITE_ROUTE_WATCH && route != YOUTUBE_LITE_ROUTE_HOME
        && supplemental != NULL && supplemental_length != 0;
    bool raw_source_required = route == YOUTUBE_LITE_ROUTE_WATCH && !parsed_watch;
    if (budget == NULL || url == NULL || route == YOUTUBE_LITE_ROUTE_NONE
        || (raw_source_required && (source == NULL || source_length == 0))
        || source_length > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || source_bytes > YOUTUBE_LITE_MAXIMUM_SOURCE_BYTES
        || supplemental_length > LITE_SUPPLEMENTAL_LIMIT(route)
        || (supplemental_length != 0 && supplemental == NULL)) {
        youtube_error(error, error_size, "invalid bounded YouTube build data");
        return NULL;
    }
    YoutubeLiteBuildWork *work = budget_calloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*work));
    if (work == NULL) {
        youtube_error(error, error_size,
                   "YouTube cooperative build exceeded its memory bound");
        return NULL;
    }
    work->budget = budget;
    work->url = url;
    work->source = source;
    work->source_length = source_length;
    work->source_bytes = source_bytes;
    work->supplemental = supplemental;
    work->supplemental_length = supplemental_length;
    work->route = route;
    work->language = tilefinch_ui_translation_bound_language();
    work->html.budget = budget;
    work->comments_requested = route == YOUTUBE_LITE_ROUTE_WATCH
        && youtube_lite_comments_view_requested(url);
    work->description_requested = (route == YOUTUBE_LITE_ROUTE_WATCH
        || route == YOUTUBE_LITE_ROUTE_CHANNEL) && youtube_lite_description_view_requested(url);
    work->compact_results = compact_results;
    work->channel_banners = lite_channel_banners_requested(url);
    work->personalized_feed = lite_feed_requested(url);
    if (route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        if (!youtube_lite_query_value(url, "list", work->playlist_id, sizeof(work->playlist_id))
            || !youtube_lite_valid_account_id(work->playlist_id, false)) {
            budget_free(budget, work); return NULL;
        }
        char number[16];
        if (youtube_lite_query_value(url, "tilefinch_offset", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->playlist_offset = n;
        }
        if (youtube_lite_query_value(url, "tilefinch_base", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u - work->playlist_offset) { budget_free(budget, work); return NULL; }
            work->playlist_base = n;
        }
        if (youtube_lite_query_value(url, "tilefinch_row", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->playlist_row_cursor = true;
            work->playlist_row_offset = n;
        }
    }
    if (route == YOUTUBE_LITE_ROUTE_SEARCH
        || route == YOUTUBE_LITE_ROUTE_PLAYLISTS
        || route == YOUTUBE_LITE_ROUTE_HISTORY) {
        char number[16];
        if (youtube_lite_query_value(url, "tilefinch_row", number, sizeof(number))) {
            char *end; unsigned long n = strtoul(number, &end, 10);
            if (!number[0] || *end || n > 65535u) { budget_free(budget, work); return NULL; }
            work->list_row_offset = n;
        }
    }
    if (youtube_lite_query_value(url, "tilefinch_save", work->save_video, sizeof(work->save_video))
        && !youtube_lite_valid_video_id(work->save_video)) work->save_video[0] = '\0';
    youtube_lite_search_query(url, work->query);
    if (route == YOUTUBE_LITE_ROUTE_WATCH)
        (void) youtube_watch_url_video_id(url, work->watch.video.id);
    if (direct_search_continuation) {
        work->decoded = supplemental;
        work->decoded_length = supplemental_length;
    } else {
        work->decoded = decoded;
        work->decoded_length = decoded_length;
    }
    if (route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        size_t base;
        unsigned tab;
        (void) lite_channel_path(url, &base, &tab);
        work->channel.tab = (unsigned char) tab;
        work->channel.subscribed = -1;
    }
    if (work->decoded != NULL && work->decoded_length != 0
        && route != YOUTUBE_LITE_ROUTE_CHANNEL) {
        work->phase = YOUTUBE_LITE_BUILD_VIDEOS;
    } else {
        lite_build_after_videos(work);
    }
    return work;
}

static void lite_build_video_pump(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        if (work->scan_offset >= work->decoded_length) {
            lite_build_after_videos(work); return;
        }
        YoutubeLiteSpan scope = youtube_lite_build_window(work->decoded,
            work->decoded_length, work->scan_offset), renderer;
        YoutubeLiteVideo record;
        if (lite_parse_playlist_card(&scope, &renderer, &record)) {
            /* Every card that names a playlist is a row, so each slice of
               the same response numbers its rows alike. */
            size_t row = record.playlist_id[0] != '\0'
                ? work->list_rows++ : SIZE_MAX;
            if (row != SIZE_MAX && row >= work->list_row_offset
                && work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS) {
                work->list_more = true;
                work->list_next_row = row;
                lite_build_after_videos(work);
                return;
            }
            bool duplicate = false;
            for (size_t i = 0; i < work->video_count; i++)
                duplicate |= strcmp(work->videos[i].playlist_id, record.playlist_id) == 0;
            if (row != SIZE_MAX && row >= work->list_row_offset && !duplicate)
                work->videos[work->video_count++] = record;
            lite_build_seek(work, (size_t) (renderer.end - work->decoded));
        } else {
            (void) lite_next_continuation(scope.start, (size_t) (scope.end - scope.start),
                                        work->next_continuation);
            if (scope.end == work->decoded + work->decoded_length)
                lite_build_after_videos(work);
            else lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
        }
        return;
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HOME && !work->personalized_feed) {
        if (work->scan_offset >= work->decoded_length
            || work->topic_count >= YOUTUBE_LITE_MAXIMUM_TOPICS) {
            lite_build_after_videos(work);
            return;
        }
        YoutubeLiteSpan scope = youtube_lite_build_window(
            work->decoded, work->decoded_length, work->scan_offset);
        YoutubeLiteSpan renderer;
        YoutubeLiteTopic topic;
        if (lite_next_topic(scope, &renderer, &topic)) {
            lite_topic_append(work->topics, &work->topic_count, &topic);
            lite_build_seek(work, (size_t) (renderer.end - work->decoded));
        } else if (scope.end == work->decoded + work->decoded_length) {
            lite_build_after_videos(work);
        } else {
            lite_build_seek(work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
        }
        return;
    }
    if (work->scan_offset >= work->decoded_length
        || (work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS
            && work->route != YOUTUBE_LITE_ROUTE_SEARCH
            && work->route != YOUTUBE_LITE_ROUTE_CHANNEL
            && work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
            && work->route != YOUTUBE_LITE_ROUTE_HISTORY)) {
        lite_build_after_videos(work);
        return;
    }
    if (work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS
        && work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        /* Once the bounded result table is full, only the next-page token is
           useful. The object-window parser below deliberately overlaps each
           16 KiB advance by 32 KiB so a renderer cannot straddle a window;
           repeating that scan across the remainder of a large response did
           roughly three times the necessary lexical work. Find continuation
           objects once, then parse only their bounded object windows. */
        size_t found = 0, offset = work->scan_offset;
        YoutubeLiteScanStatus status = youtube_lite_bytes_scan_pump(
            work->decoded, work->decoded_length, work->decoded_length,
            "\"continuationItemRenderer\"", &offset, &found);
        lite_build_seek(work, offset);
        if (status == YOUTUBE_LITE_SCAN_FOUND) {
            size_t remaining = work->decoded_length - found;
            size_t window = YOUTUBE_LITE_BUILD_OBJECT_BYTES
                          + YOUTUBE_LITE_BUILD_SCAN_BYTES;
            if (window > remaining) window = remaining;
            char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
            if (lite_next_continuation(
                    work->decoded + found, window, token)) {
                snprintf(work->next_continuation,
                         sizeof(work->next_continuation), "%s", token);
            }
            return;
        }
        if (status == YOUTUBE_LITE_SCAN_EXHAUSTED) {
            lite_build_after_videos(work);
        }
        return;
    }
    YoutubeLiteSpan scope = youtube_lite_build_window(
        work->decoded, work->decoded_length, work->scan_offset);
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH
        || work->route == YOUTUBE_LITE_ROUTE_CHANNEL
        || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
        || work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
        if (lite_next_continuation(
                scope.start, (size_t) (scope.end - scope.start), token)) {
            snprintf(
                work->next_continuation,
                sizeof(work->next_continuation), "%s", token);
        }
    }
    YoutubeLiteSpan renderer = {0};
    size_t kind = 0;
    /* Discover the localized watch header in the renderer walk already
       needed for result cards. A separate key scan doubled the overlapping
       JSON-window work on PSP until the header happened to be found. */
    bool found = (work->video_count < YOUTUBE_LITE_MAXIMUM_RESULTS
                 || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
                 || work->route == YOUTUBE_LITE_ROUTE_SEARCH
                 || work->route == YOUTUBE_LITE_ROUTE_HISTORY)
        && youtube_lite_next_video_renderer(
            &scope, scope.start,
            (work->route == YOUTUBE_LITE_ROUTE_WATCH
                && !work->watch_description_header_found
                ? LITE_RENDERER_KEYS_DESCRIPTION : 0u)
            | (work->route == YOUTUBE_LITE_ROUTE_WATCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY
                ? LITE_RENDERER_KEYS_RELATED : 0u),
            &renderer, &kind);
    if (found) {
        if (kind == YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER) {
            lite_watch_description_header(&renderer, &work->watch);
            work->watch_description_header_found = true;
            /* Description has no recommendation cards. Once its localized
               metadata is known, the remaining initial-data tail cannot
               contribute visible content; retain the ordinary bounded
               player-metadata phases, but stop this renderer walk. */
            if (work->description_requested) {
                lite_build_after_videos(work);
                return;
            }
            lite_build_seek(
                work, (size_t) (renderer.end - work->decoded));
            return;
        }
        if ((kind > YOUTUBE_LITE_RENDERER_DESCRIPTION_HEADER
                || (kind == YOUTUBE_LITE_RENDERER_LOCKUP
                    && work->route == YOUTUBE_LITE_ROUTE_WATCH
                    && !work->description_requested))
            && lite_related_extra(&renderer, kind, work->route == YOUTUBE_LITE_ROUTE_WATCH,
                &work->watch, work->description_requested ? NULL : work->videos,
                &work->video_count)) {
            lite_build_seek(
                work, (size_t) (renderer.end - work->decoded));
            return;
        }
        YoutubeLiteVideo parsed;
        if (!work->description_requested
            /* A playlist response also carries unrelated recommendations.
               Only playlist entries belong in its editable rows. */
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
                || kind == YOUTUBE_LITE_RENDERER_PLAYLIST_VIDEO
                || kind == YOUTUBE_LITE_RENDERER_LOCKUP)
            && youtube_lite_parse_video_entry(&renderer, kind,
                   work->route == YOUTUBE_LITE_ROUTE_PLAYLIST, &parsed)
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
                || kind != YOUTUBE_LITE_RENDERER_LOCKUP
                || youtube_lite_playlist_lockup_matches(&renderer, work->playlist_id, parsed.id))
            && (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
                || work->route == YOUTUBE_LITE_ROUTE_SEARCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY
                || !youtube_lite_video_duplicate(
                    work->videos, work->video_count, parsed.id))) {
            /* Display slices count every row; queue positions count only
               playable videos. Keep a separate raw cursor so even a whole
               slice of unavailable entries advances without losing rows. */
            if (work->route == YOUTUBE_LITE_ROUTE_SEARCH
                || work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
                /* A repeat is still a row, so every slice of the response
                   numbers its rows alike; it is only not shown twice in
                   one slice. */
                size_t row = work->list_rows++;
                if (row >= work->list_row_offset
                    && work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS) {
                    work->list_more = true;
                    work->list_next_row = row;
                    lite_build_after_videos(work);
                    return;
                }
                if (row >= work->list_row_offset
                    && !youtube_lite_video_duplicate(
                        work->videos, work->video_count, parsed.id))
                    work->videos[work->video_count++] = parsed;
            } else if (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST)
                work->videos[work->video_count++] = parsed;
            else {
                size_t row = work->playlist_rows++;
                bool eligible = work->playlist_row_cursor
                    ? row >= work->playlist_row_offset
                    : work->playlist_seen >= work->playlist_offset;
                if (!parsed.unplayable) work->playlist_seen++;
                if (!eligible) {
                    lite_build_seek(work, (size_t) (renderer.end - work->decoded));
                    return;
                }
                if (work->video_count >= YOUTUBE_LITE_MAXIMUM_RESULTS) {
                    /* This row starts the next slice of the same response.
                       Only its final slice needs the server continuation.
                       Keep the separate title and ownership scan. */
                    work->playlist_more = true;
                    work->playlist_next_row = row;
                    lite_build_after_videos(work);
                    return;
                }
                work->videos[work->video_count++] = parsed;
                if (!parsed.unplayable) work->playlist_playable++;
            }
        }
        lite_build_seek(
            work, (size_t) (renderer.end - work->decoded));
        return;
    }
    if (scope.end == work->decoded + work->decoded_length) {
        lite_build_after_videos(work);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static void lite_build_watch_marker_pump(YoutubeLiteBuildWork *work)
{
    if (work->scan_offset >= work->source_length) {
        youtube_lite_build_after_watch(work);
        return;
    }
    size_t from = work->scan_offset;
    size_t stop = work->source_length - from > YOUTUBE_LITE_BUILD_SCAN_BYTES
        ? from + YOUTUBE_LITE_BUILD_SCAN_BYTES : work->source_length;
    YoutubePageDataSite site;
    if (youtube_lite_page_data_find(work->source, work->source_length, &from,
                               stop, YOUTUBE_PAGE_DATA_PLAYER, &site)) {
        work->metadata_start = site.value;
        lite_build_seek(work, work->metadata_start);
        work->phase = YOUTUBE_LITE_BUILD_WATCH_DETAILS;
    } else if (stop == work->source_length) {
        youtube_lite_build_after_watch(work);
    } else {
        lite_build_seek(work, stop);
    }
}

static void lite_build_watch_key_pump(
    YoutubeLiteBuildWork *work, const char *key, bool details)
{
    if (work->scan_offset >= work->source_length) {
        lite_build_seek(work, work->metadata_start);
        if (details) {
            work->phase = YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT;
        } else {
            youtube_lite_build_after_watch(work);
        }
        return;
    }
    YoutubeLiteSpan scope = youtube_lite_build_window(
        work->source, work->source_length, work->scan_offset);
    YoutubeLiteSpan value = {0};
    if (youtube_lite_json_key(&scope, key, NULL, &value)) {
        if (details) {
            lite_watch_details(&value, &work->watch, work->language);
            work->watch_details_found = true;
            lite_build_seek(work, work->metadata_start);
            work->phase = YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT;
        } else {
            lite_watch_microformat(&value, &work->watch);
            work->watch_microformat_found = true;
            youtube_lite_build_after_watch(work);
        }
    } else if (scope.end == work->source + work->source_length) {
        lite_build_seek(work, work->source_length);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static void lite_build_comments_pump(YoutubeLiteBuildWork *work)
{
    if (work->scan_offset >= work->supplemental_length) {
        youtube_lite_build_begin_emission(work);
        return;
    }
    YoutubeLiteSpan scope = youtube_lite_build_window(
        work->supplemental, work->supplemental_length,
        work->scan_offset);
    if (!work->comments_count_found) {
        YoutubeLiteSpan header;
        if (youtube_lite_json_key(
                &scope, "commentsHeaderRenderer", NULL, &header)) {
            work->comments_count_found =
                youtube_lite_text_runs(
                    &header, "commentsCount",
                    work->comments_count,
                    sizeof(work->comments_count))
                || youtube_lite_text_runs(
                    &header, "countText",
                    work->comments_count,
                    sizeof(work->comments_count));
        }
    }
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    if (lite_next_continuation(
            scope.start, (size_t) (scope.end - scope.start), token)) {
        snprintf(
            work->next_continuation,
            sizeof(work->next_continuation), "%s", token);
    }
    YoutubeLiteSpan renderer = {0};
    bool found = work->comment_count < YOUTUBE_LITE_MAXIMUM_COMMENTS
        && youtube_lite_json_key(
            &scope, "commentRenderer", NULL, &renderer);
    if (found) {
        YoutubeLiteComment parsed;
        if (lite_parse_comment_renderer(&renderer, &parsed))
            work->comments[work->comment_count++] = parsed;
        lite_build_seek(
            work, (size_t) (renderer.end - work->supplemental));
        return;
    }
    if (scope.end
        == work->supplemental + work->supplemental_length) {
        youtube_lite_build_begin_emission(work);
    } else {
        lite_build_seek(
            work, work->scan_offset + YOUTUBE_LITE_BUILD_SCAN_BYTES);
    }
}

static bool lite_build_emit_header(YoutubeLiteBuildWork *work)
{
    char title[YOUTUBE_LITE_TITLE_LIMIT + 32];
    if (work->route == YOUTUBE_LITE_ROUTE_HOME) {
        snprintf(title, sizeof(title), "YouTube");
    } else if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
        || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        snprintf(title, sizeof(title), "%s", work->watch.video.title[0]
            ? work->watch.video.title : tilefinch_ui_logical_text("Playlists"));
    } else if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        snprintf(title, sizeof(title), "%s%s",
                 work->query[0] == '\0' ? "" : work->query,
                 work->query[0] == '\0'
                    ? "YouTube Search" : " - YouTube");
    } else if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
        snprintf(title, sizeof(title), "%s", work->channel.name[0]
            ? work->channel.name : "YouTube Channel");
    } else if (work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        snprintf(title, sizeof(title), "%s", tilefinch_ui_logical_text("History"));
    } else {
        snprintf(
            title, sizeof(title), "%s", work->watch.video.title);
    }
    return youtube_lite_html_header(
        &work->html, work->query, title,
        work->route == YOUTUBE_LITE_ROUTE_HOME
            && !(work->signed_in && youtube_lite_signout_confirmation(work->url)),
        work->compact_results, work->personalized_feed || work->signed_in,
        work->route == YOUTUBE_LITE_ROUTE_WATCH
            ? LITE_PAGE_WATCH : work->route == YOUTUBE_LITE_ROUTE_CHANNEL
            ? LITE_PAGE_CHANNEL : LITE_PAGE_PLAIN,
        work->route == YOUTUBE_LITE_ROUTE_SEARCH ? work->url : NULL);
}

static bool lite_build_emit_intro(YoutubeLiteBuildWork *work)
{
    YoutubeLiteHtml *html = &work->html;
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS || work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
            bool okay = lite_html_wrapped(html, "<div class=playlist-heading><h1>",
                strcmp(work->playlist_id, "WL") == 0
                    ? tilefinch_ui_logical_text("Watch Later") : work->watch.video.title[0]
                    ? work->watch.video.title : tilefinch_ui_logical_text("Playlist"),
                "</h1>");
            size_t first = 0;
            while (first < work->video_count && work->videos[first].unplayable) first++;
            if (okay && first < work->video_count)
                okay = youtube_lite_html_format(html,
                    "<a id=yt-play-all autofocus class=comments-link data-tilefinch-provider-media "
                    "href=\"https://www.youtube.com/watch?v=%s&amp;tilefinch_queue=all\">", work->videos[first].id)
                    && youtube_lite_html_escape(html, tilefinch_ui_logical_text("Play all"))
                    && youtube_lite_html_text(html, "</a>");
            return okay && youtube_lite_html_text(html, "</div>")
                && (!work->playlist_editable || lite_html_account_notice(html))
                && (work->video_count || youtube_lite_html_ui_markup(html,
                    "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>"));
        }
        bool okay = lite_html_library_nav(html)
            && youtube_lite_html_ui_markup(html, work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
                ? "<h1>{{Your playlists}}</h1>" : strcmp(work->playlist_id, "WL") == 0
                ? "<h1>{{Watch Later}}</h1>" : "<h1>{{Playlist}}</h1>")
            && lite_html_account_notice(html);
        if (work->video_count == 0u) okay = okay && youtube_lite_html_ui_markup(html,
            "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>");
        return okay;
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HOME) {
        if (work->personalized_feed) {
            char feed[24] = {0};
            (void) youtube_lite_query_value(work->url, "tilefinch_feed", feed, sizeof(feed));
            return youtube_lite_html_ui_markup(html, strcmp(feed, "subscriptions") == 0
                ? "<h1>{{Your subscriptions}}</h1>" : "<h1>{{Recommended for you}}</h1>")
                && lite_html_feed_notice(html, true, true)
                && (work->video_count != 0 || youtube_lite_html_ui_markup(html,
                    "<p class=empty>{{No videos are available in this feed yet.}}</p>"));
        }
        if (work->signed_in && youtube_lite_signout_confirmation(work->url))
            return lite_html_signout_confirm(html);
        return ((youtube_lite_topics_requested(work->url) && work->topic_count != 0)
            || lite_html_home_hero(html, work->signed_in))
            && lite_html_feed_notice(html, false, work->signed_in)
            && (!youtube_lite_topics_requested(work->url)
                || lite_html_topics(html, work->topics, work->topic_count));
    }
    if (work->route == YOUTUBE_LITE_ROUTE_HISTORY) {
        /* Signed out, no request is made: point to sign-in instead. */
        return lite_html_library_nav(html)
            && youtube_lite_html_ui_markup(html, "<h1>{{History}}</h1>")
            && (work->signed_in
                ? work->video_count != 0 || youtube_lite_html_ui_markup(html,
                    "<p class=empty>{{No entries were returned. Sign in or try again.}}</p>")
                : youtube_lite_html_ui_markup(html,
                    "<p class=empty>{{Sign in to view your history.}}</p>"
                    "<p><a id=yt-history-signin autofocus class=comments-link href=\"" YOUTUBE_LITE_SIGNIN_HTML_URL "\">{{Sign in}}</a></p>"));
    }
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        return lite_html_search_intro(html, work->video_count);
    }
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_channel_intro(work);
    YoutubeLiteWatch *watch = &work->watch;
    bool ok = lite_html_watch_intro(
        html, watch,
        !work->comments_requested && !work->description_requested,
        (unsigned) (youtube_watch_url_start_time_us(work->url) / 1000000u), work->signed_in);
    return ok;
}

static bool lite_build_emit_description(YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL)
        return lite_build_channel_description(work);
    if (work->route != YOUTUBE_LITE_ROUTE_WATCH) return true;
    YoutubeLiteHtml *html = &work->html;
    YoutubeLiteWatch *watch = &work->watch;
    char resume[32];
    lite_resume_suffix(work->url, resume);
    bool ok = true;
    if (watch->description[0] != '\0') {
        ok = youtube_lite_html_ui_markup(
                 html, "<h2>{{Description}}</h2><div id=description class=description>")
            && (work->description_requested
                ? lite_html_multiline(html, watch->description)
                : lite_html_description_summary(
                      html, watch->description))
            && youtube_lite_html_text(html, "</div>");
    }
    if (ok && watch->description[0] != '\0') {
        if (!work->description_requested)
            ok = lite_html_ui_format(
                html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s&amp;tilefinch_view=description#description\">{{View full description}}</a></p>",
                watch->video.id, resume);
        else
            ok = lite_html_ui_format(
                html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s\">{{Back to video}}</a></p>",
                watch->video.id, resume);
    }
    if (ok && !work->comments_requested
        && !work->description_requested) {
        ok = lite_html_ui_format(
            html, "<p><a class=comments-link href=\"https://www.youtube.com/watch?v=%s%s&amp;tilefinch_view=comments#comments\">{{View comments}}</a></p>",
            watch->video.id, resume);
    }
    return ok;
}

static bool lite_build_emit_comments_header(YoutubeLiteBuildWork *work)
{
    YoutubeLiteHtml *html = &work->html;
    bool ok = youtube_lite_html_ui_markup(
        html, "<section id=comments><h2>{{Comments}}");
    if (ok && work->comments_count[0] != '\0')
        ok = lite_html_wrapped(html, " (", work->comments_count, ")");
    ok = ok && youtube_lite_html_text(html, "</h2>");
    if (ok && work->comment_count == 0)
        ok = youtube_lite_html_ui_markup(
            html, "<p class=empty>{{No comments to show.}}</p>");
    return ok;
}

static bool lite_build_emit_comments_end(YoutubeLiteBuildWork *work)
{
    bool ok = true;
    if (work->next_continuation[0] != '\0') {
        char base[512];
        snprintf(
            base, sizeof(base),
            "https://www.youtube.com/watch?v=%s"
            "&tilefinch_view=comments&tilefinch_token=",
            work->watch.video.id);
        ok = lite_html_continuation_link(
            &work->html, base, work->next_continuation,
            "Load more comments");
    }
    return ok && youtube_lite_html_text(&work->html, "</section>");
}

static bool lite_playlist_next_url(YoutubeLiteBuildWork *work, char *url, size_t capacity)
{
    url[0] = '\0';
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    size_t offset = 0, base = work->playlist_base;
    if (work->playlist_more) {
        (void) youtube_lite_query_value(work->url, "tilefinch_token", token, sizeof(token));
        offset = work->playlist_offset + work->playlist_playable;
    } else {
        snprintf(token, sizeof(token), "%s", work->next_continuation);
        if (!token[0]) return true;
        base += work->playlist_seen;
    }
    if (base > 65535u || offset > 65535u - base
        || work->playlist_next_row > 65535u) return false;
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u];
    if (!youtube_lite_url_encode(token, encoded, sizeof(encoded))) return false;
    int n = snprintf(url, capacity,
        "https://www.youtube.com/playlist?list=%s&tilefinch_base=%zu&tilefinch_offset=%zu&tilefinch_row=%zu%s%s",
        work->playlist_id, base, offset, work->playlist_more ? work->playlist_next_row : 0u,
        token[0] ? "&tilefinch_token=" : "", encoded);
    return n > 0 && (size_t) n < capacity;
}

/* "Load more" for the rows of this response past the slice: the same
   page (and continuation token, if any) from row list_next_row. */
static bool lite_html_row_cursor_link(YoutubeLiteBuildWork *work)
{
    char token[YOUTUBE_LITE_CONTINUATION_LIMIT] = {0};
    char encoded[YOUTUBE_LITE_CONTINUATION_LIMIT * 3u] = {0};
    (void) youtube_lite_query_value(work->url, "tilefinch_token", token, sizeof(token));
    if (!youtube_lite_url_encode(token, encoded, sizeof(encoded))
        || work->list_next_row > 65535u) return false;
    char base[1024];
    int count;
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        char encoded_query[YOUTUBE_LITE_QUERY_LIMIT * 3u] = {0};
        char suffix[96];
        if (!youtube_lite_url_encode(work->query, encoded_query, sizeof(encoded_query))
            || !lite_filter_suffix(work->url, suffix)) return false;
        count = snprintf(base, sizeof(base),
            "https://www.youtube.com/results?search_query=%s%s&",
            encoded_query, suffix);
    } else if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS) {
        count = snprintf(base, sizeof(base),
            "https://www.youtube.com/feed/playlists?tilefinch_save=%s&",
            work->save_video);
    } else {
        TilefinchUrl url;
        if (!tilefinch_url_parse(work->url, &url)) return false;
        count = snprintf(base, sizeof(base), "https://www.youtube.com%.*s?",
            (int) url.path_length, url.value + url.path_offset);
    }
    if (count <= 0 || (size_t) count >= sizeof(base)) return false;
    char row[48];
    snprintf(row, sizeof(row), "tilefinch_row=%zu", work->list_next_row);
    return youtube_lite_html_text(&work->html, "<p><a class=more href=\"")
        && youtube_lite_html_escape(&work->html, base)
        && (token[0] == '\0'
            || (youtube_lite_html_text(&work->html, "tilefinch_token=")
                && youtube_lite_html_text(&work->html, encoded)
                && youtube_lite_html_text(&work->html, "&amp;")))
        && youtube_lite_html_text(&work->html, row)
        && youtube_lite_html_text(&work->html, "\">")
        && youtube_lite_html_escape(&work->html, tilefinch_ui_logical_text(
            work->route == YOUTUBE_LITE_ROUTE_SEARCH
                ? "Load more results" : "Load more"))
        && youtube_lite_html_text(&work->html, "</a></p>");
}

static bool lite_build_emit_search_continuation(
    YoutubeLiteBuildWork *work)
{
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        char next[2048];
        return lite_playlist_next_url(work, next, sizeof(next))
            && (!next[0] || (youtube_lite_html_text(&work->html, "<p><a class=more href=\"")
                && youtube_lite_html_escape(&work->html, next)
                && youtube_lite_html_ui_markup(&work->html, "\">{{Load more}}</a></p>")));
    }
    if (work->list_more) return lite_html_row_cursor_link(work);
    if ((work->route != YOUTUBE_LITE_ROUTE_SEARCH
        && work->route != YOUTUBE_LITE_ROUTE_CHANNEL
        && work->route != YOUTUBE_LITE_ROUTE_PLAYLIST
        && work->route != YOUTUBE_LITE_ROUTE_PLAYLISTS
        && work->route != YOUTUBE_LITE_ROUTE_HISTORY)
        || work->next_continuation[0] == '\0') return true;
    char base[1024];
    if (work->route == YOUTUBE_LITE_ROUTE_SEARCH) {
        if (!lite_search_continuation_base(work->url, work->query, base, sizeof(base))) return false;
    } else {
        TilefinchUrl url;
        if (!tilefinch_url_parse(work->url, &url)) return false;
        int count = work->route == YOUTUBE_LITE_ROUTE_PLAYLIST
            ? snprintf(base, sizeof(base), "https://www.youtube.com/playlist?list=%s&tilefinch_token=", work->playlist_id)
            : work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS
            ? snprintf(base, sizeof(base), "https://www.youtube.com/feed/playlists?tilefinch_save=%s&tilefinch_token=", work->save_video)
            : snprintf(base, sizeof(base), "https://www.youtube.com%.*s?tilefinch_token=",
                (int) url.path_length, url.value + url.path_offset);
        if (count <= 0 || (size_t) count >= sizeof(base)) return false;
    }
    return lite_html_continuation_link(
        &work->html, base, work->next_continuation,
        work->route == YOUTUBE_LITE_ROUTE_SEARCH ? "Load more results"
            : work->route == YOUTUBE_LITE_ROUTE_CHANNEL
                && work->channel.tab != LITE_CHANNEL_PLAYLISTS ? "More videos" : "Load more");
}

void youtube_lite_build_work_pump(YoutubeLiteBuildWork *work)
{
    if (work == NULL || work->phase >= YOUTUBE_LITE_BUILD_DONE) return;
    bool ok = true;
    switch (work->phase) {
    case YOUTUBE_LITE_BUILD_VIDEOS:
        lite_build_video_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_LIBRARY_METADATA:
        lite_build_library_metadata_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_MARKER:
        lite_build_watch_marker_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_DETAILS:
        lite_build_watch_key_pump(
            work, "videoDetails", true);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_MICROFORMAT:
        lite_build_watch_key_pump(
            work, "playerMicroformatRenderer", false);
        return;
    case YOUTUBE_LITE_BUILD_WATCH_CHAPTERS:
        lite_build_chapters_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_COMMENTS:
        lite_build_comments_pump(work);
        return;
    case YOUTUBE_LITE_BUILD_EMIT_HEADER:
        ok = lite_build_emit_header(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_INTRO;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_INTRO:
        ok = lite_build_emit_intro(work);
        work->phase = work->recent_video
            ? YOUTUBE_LITE_BUILD_EMIT_RECENT : YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_RECENT:
        if (work->recent_video) {
            const YoutubeLiteVideo *recent = &work->watch.video;
            ok = youtube_lite_html_ui_markup(&work->html, "<section id=yt-recent-video><h2>{{Recently watched}}</h2>");
            if (ok && recent->has_resume)
                ok = lite_html_ui_format(&work->html, "<p class=hint>{{Continue from}} %s</p>",
                    lite_clock((char[16]) {0}, recent->resume_seconds));
            else if (ok && recent->has_progress)
                ok = lite_html_ui_format(&work->html, "<p class=hint>%u%% {{watched}}</p>", recent->progress_percent);
            ok = ok && lite_html_video(&work->html, recent, false, NULL, SIZE_MAX, false)
                && youtube_lite_html_ui_markup(&work->html, "</section><h2>{{Suggestions}}</h2>");
        }
        work->phase = YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_DESCRIPTION:
        ok = lite_build_emit_description(work);
        work->phase = work->comments_requested
            ? YOUTUBE_LITE_BUILD_EMIT_COMMENTS_HEADER
            : YOUTUBE_LITE_BUILD_EMIT_UP_NEXT;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS_HEADER:
        ok = lite_build_emit_comments_header(work);
        work->emit_index = 0;
        work->phase = YOUTUBE_LITE_BUILD_EMIT_COMMENTS;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS:
        if (work->emit_index < work->comment_count) {
            ok = lite_html_comment(
                &work->html, &work->comments[work->emit_index++]);
        } else {
            work->phase = YOUTUBE_LITE_BUILD_EMIT_COMMENTS_END;
        }
        break;
    case YOUTUBE_LITE_BUILD_EMIT_COMMENTS_END:
        ok = lite_build_emit_comments_end(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_UP_NEXT;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_UP_NEXT: {
        if (work->route == YOUTUBE_LITE_ROUTE_WATCH
            && !work->description_requested && work->video_count != 0) {
            ok = youtube_lite_html_ui_markup(&work->html, "<h2>{{Up next}}</h2>");
        }
        work->emit_index = 0;
        work->phase = YOUTUBE_LITE_BUILD_EMIT_VIDEOS;
        break;
    }
    case YOUTUBE_LITE_BUILD_EMIT_VIDEOS: {
        if (work->route == YOUTUBE_LITE_ROUTE_CHANNEL) {
            ok = lite_build_channel_items_pump(work);
            break;
        }
        if ((work->route != YOUTUBE_LITE_ROUTE_HOME || work->personalized_feed)
            && !work->description_requested
            && work->emit_index < work->video_count) {
            size_t emit_index = work->emit_index++;
            const YoutubeLiteVideo *video = &work->videos[emit_index];
            if (work->route == YOUTUBE_LITE_ROUTE_PLAYLISTS)
                ok = lite_html_playlist_card(&work->html, video, work->save_video);
            else if (video->playlist)
                ok = lite_html_playlist_row(&work->html, video);
            else {
                /* The queue holds playable entries only. */
                size_t queue_index = 0;
                for (size_t i = 0; i < emit_index; i++)
                    if (!work->videos[i].unplayable) queue_index++;
                ok = video->unplayable ? lite_html_unplayable_row(&work->html, video)
                    : lite_html_video(&work->html, video,
                    work->route == YOUTUBE_LITE_ROUTE_SEARCH && emit_index == 0, work->query,
                    work->route == YOUTUBE_LITE_ROUTE_PLAYLIST ? queue_index : SIZE_MAX,
                    work->route == YOUTUBE_LITE_ROUTE_SEARCH);
                if (ok && work->route == YOUTUBE_LITE_ROUTE_PLAYLIST && work->playlist_editable)
                    ok = youtube_lite_html_text(&work->html, "<p>")
                        && lite_html_account_action(&work->html, YOUTUBE_LITE_ACTION_PLAYLIST_REMOVE,
                            work->playlist_id, video->id, "Remove from playlist", "", NULL)
                        && youtube_lite_html_text(&work->html, "</p>");
            }
        } else {
            work->phase = YOUTUBE_LITE_BUILD_EMIT_CONTINUATION;
        }
        break;
    }
    case YOUTUBE_LITE_BUILD_EMIT_CONTINUATION:
        ok = lite_build_emit_search_continuation(work);
        work->phase = YOUTUBE_LITE_BUILD_EMIT_FOOTER;
        break;
    case YOUTUBE_LITE_BUILD_EMIT_FOOTER:
        /* Visually beside the heading, but after cards in sequential focus
           order: moving down through results never stops on an idle refresh. */
        ok = (!(work->route == YOUTUBE_LITE_ROUTE_HOME && work->personalized_feed)
                || lite_html_feed_refresh(&work->html, true))
            && (work->route != YOUTUBE_LITE_ROUTE_PLAYLIST || lite_html_library_nav(&work->html))
            && youtube_lite_html_text(&work->html, "</main></body></html>");
        work->phase = YOUTUBE_LITE_BUILD_DONE;
        break;
    case YOUTUBE_LITE_BUILD_DONE:
    case YOUTUBE_LITE_BUILD_FAILED:
        return;
    }
    if (!ok || work->html.failed)
        lite_build_work_fail(work);
}

/* One more entry of a player queue, its title cut on a character boundary.
   The caller has checked that the page has room. */
void youtube_lite_queue_video(YoutubePlaylistPage *page, const YoutubeLiteVideo *video)
{
    YoutubePlaylistEntry *entry = &page->entries[page->count++];
    memcpy(entry->video_id, video->id, sizeof(entry->video_id));
    size_t length = strlen(video->title);
    if (length >= sizeof(entry->title))
        length = tilefinch_utf8_complete_prefix(video->title, sizeof(entry->title) - 1u);
    memcpy(entry->title, video->title, length);
    entry->title[length] = '\0';
}

bool youtube_lite_build_work_take_document(
    YoutubeLiteBuildWork *work, YoutubeLiteDocument *document)
{
    if (work == NULL || document == NULL
        || work->phase != YOUTUBE_LITE_BUILD_DONE
        || work->html.data == NULL) return false;
    YoutubePlaylistPage *playlist = NULL;
    if (work->route == YOUTUBE_LITE_ROUTE_PLAYLIST) {
        playlist = budget_calloc_category(work->budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*playlist));
        if (!playlist) { lite_build_work_fail(work); return false; }
        playlist->first = work->playlist_base + work->playlist_offset;
        playlist->count = 0;
        for (size_t at = 0; at < work->video_count; at++) {
            if (!work->videos[at].unplayable)
                youtube_lite_queue_video(playlist, &work->videos[at]);
        }
        if (!lite_playlist_next_url(work, playlist->next_url, sizeof(playlist->next_url))) {
            budget_free(work->budget, playlist); lite_build_work_fail(work); return false;
        }
    }
    *document = (YoutubeLiteDocument) {
        .budget = work->budget,
        .html = work->html.data,
        .html_length = work->html.length,
        .source_bytes = work->source_bytes + work->supplemental_length,
        .result_count = work->route == YOUTUBE_LITE_ROUTE_HOME && !work->personalized_feed
            ? work->topic_count : work->video_count + (work->recent_video ? 1u : 0u),
        .route = work->route,
        .playlist = playlist
    };
    work->html.data = NULL;
    work->html.length = 0;
    work->html.capacity = 0;
    return true;
}

void youtube_lite_build_work_destroy(YoutubeLiteBuildWork *work)
{
    if (work == NULL) return;
    Budget *budget = work->budget;
    budget_free(budget, work->html.data);
    budget_free(budget, work);
}

static bool lite_build_library_sync(Budget *budget, const char *url,
    const char *source, size_t length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document)
{
    char *owned = NULL;
    if (decoded == NULL && source != NULL) {
        owned = youtube_lite_initial_data(budget, source, length, &decoded_length);
        decoded = owned;
    }
    YoutubeLiteBuildWork *work = decoded == NULL ? NULL : youtube_lite_build_work_create(
        budget, url, NULL, 0, length, NULL, 0, decoded, decoded_length, false, false, NULL, 0);
    bool okay = false;
    if (work != NULL) {
        work->signed_in = signed_in;
        work->html.channel_switching = channel_switching;
    }
    for (unsigned i = 0; work != NULL && i < 4096u; i++) {
        youtube_lite_build_work_pump(work);
        if (work->phase == YOUTUBE_LITE_BUILD_FAILED) break;
        if (youtube_lite_build_work_take_document(work, document)) { okay = true; break; }
    }
    youtube_lite_build_work_destroy(work);
    budget_free(budget, owned);
    return okay;
}

/* The pure builder's form of the cooperative watch and history build. */
static bool lite_build_work_sync(Budget *budget, const char *url,
    const char *source, size_t source_length, const char *supplemental,
    size_t supplemental_length, const char *decoded, size_t decoded_length,
    bool signed_in, bool channel_switching, YoutubeLiteDocument *document,
    char *error, size_t error_size)
{
    char *owned = NULL;
    if (decoded == NULL && source != NULL && source_length != 0) {
        owned = youtube_lite_initial_data(budget, source, source_length, &decoded_length);
        decoded = owned;
    }
    YoutubeLiteBuildWork *work = youtube_lite_build_work_create(budget, url, source,
        source_length, source_length, supplemental, supplemental_length, decoded,
        decoded_length, lite_compact_results_requested(url), false, error, error_size);
    bool okay = false;
    if (work != NULL) {
        work->signed_in = signed_in;
        work->html.channel_switching = channel_switching;
    }
    for (unsigned i = 0; work != NULL && i < 65536u; i++) {
        youtube_lite_build_work_pump(work);
        if (work->phase == YOUTUBE_LITE_BUILD_FAILED) break;
        if (youtube_lite_build_work_take_document(work, document)) { okay = true; break; }
    }
    if (work != NULL && !okay)
        youtube_error(error, error_size, "YouTube lite HTML exceeded its memory bound");
    youtube_lite_build_work_destroy(work);
    budget_free(budget, owned);
    return okay;
}
