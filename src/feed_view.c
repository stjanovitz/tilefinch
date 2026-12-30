#include "tilefinch/feed_view.h"
#include "tilefinch/fetch.h"
#include "tilefinch/session.h"
#ifndef TILEFINCH_LIBRARY
#include "tilefinch/ui_language.h"
#endif
#include "tilefinch/utf8_encode.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct { const char *s; size_t n; } Span;

static bool is(Span a, const char *b)
{
    return a.n == strlen(b) && !strncasecmp(a.s, b, a.n);
}

static bool space(char c) { return isspace((unsigned char)c) != 0; }

static Span trim(Span s)
{
    while (s.n && space(*s.s)) { s.s++; s.n--; }
    while (s.n && space(s.s[s.n - 1])) s.n--;
    return s;
}

static Span attr(lxb_dom_node_t *node, const char *name)
{
    size_t len = 0;
    const char *s = document_attribute(node, name, &len);
    return trim((Span){s, s ? len : 0});
}

bool feed_content_type(const char *mime, bool include_xml)
{
    if (!mime) return false;
    Span t = trim((Span){mime, strcspn(mime, ";")});
    return is(t, "application/rss+xml") || is(t, "application/atom+xml")
        || (include_xml && (is(t, "application/xml") || is(t, "text/xml")
                            || is(t, "application/rdf+xml")));
}

static bool listing_url(const char *url)
{
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed) || parsed.has_query
        || parsed.has_fragment) return false;
    Span path = {url + parsed.path_offset, parsed.path_length};
    if (path.n && path.s[path.n - 1] == '/') path.n--;
    /* A feed on an arbitrary article or search page usually describes
       the entire publication. Never silently trade that page for its index. */
    return !path.n || is(path, "/news") || is(path, "/blog")
        || is(path, "/sport") || is(path, "/latest") || is(path, "/index.html");
}

void feed_discover(PocDocument *doc, const char *url, FeedChoices *out,
                   size_t selection, char *target)
{
    *out = (FeedChoices){0};
    if (target) target[0] = 0;
    if (!doc || doc->feed_view || !url) return;
    lxb_dom_node_t *head = document_head_node(doc);
    if (!head) return;
    out->listing = listing_url(url);
    char base[TILEFINCH_URL_SERIALIZED_LIMIT] = "";
    unsigned remaining = 512;
    /* A noscript image or other body content can end the parsed head
       before the final metadata links. Offer those links manually, but
       don't let body content opt a page into automatic navigation. */
    bool in_body = false;
    for (lxb_dom_node_t *n = head->first_child; remaining; n = n->next) {
        if (!n) {
            if (in_body) break;
            lxb_dom_node_t *body = document_body_node(doc);
            if (!body || !(n = body->first_child)) break;
            in_body = true;
            if (remaining > 64) remaining = 64;
        }
        remaining--;
        if (n->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (n->local_name == LXB_TAG_META && is(attr(n, "property"), "og:type")
            && is(attr(n, "content"), "article")) out->listing = false;
        if (n->local_name != LXB_TAG_LINK || out->count == FEED_VIEW_CHOICES
            || !is(attr(n, "rel"), "alternate")) continue;
        Span type = attr(n, "type"), href = attr(n, "href");
        if ((!is(type, "application/rss+xml") && !is(type, "application/atom+xml"))
            || !href.n || href.n >= sizeof(base) || memchr(href.s, 0, href.n)) continue;
        if (!base[0] && !document_base_url(doc, url, base, sizeof(base))) return;
        char ref[TILEFINCH_URL_SERIALIZED_LIMIT], dest[TILEFINCH_URL_SERIALIZED_LIMIT];
        memcpy(ref, href.s, href.n);
        ref[href.n] = 0;
        if (!tilefinch_url_resolve(base, ref, dest, sizeof(dest))
            || !strcmp(dest, url)) continue;
        if (in_body) out->listing = false;
        if (selection == out->count && target) strcpy(target, dest);
        Span title = attr(n, "title");
        char *label = out->label[out->count++];
        if (title.n) {
            size_t len = title.n < FEED_VIEW_LABEL ? title.n : FEED_VIEW_LABEL - 1;
            len = tilefinch_utf8_complete_prefix(title.s, len);
            for (size_t i = 0; i < len; i++) label[i] = space(title.s[i]) ? ' ' : title.s[i];
        } else snprintf(label, FEED_VIEW_LABEL, "Feed %u", (unsigned)out->count);
    }
    if (!in_body && !remaining) out->listing = false;
}

/* A small, non-recursive XML reader. Treat every publisher string as plain
   text. No DTDs, entity declarations, stylesheets or embedded markup. */
typedef struct {
    Span name, href, relation, image;
    bool close, empty;
} Tag;

static bool next_tag(const char **pos, const char *end, Tag *t)
{
    const char *p = *pos + 1;
    *t = (Tag){0};
    if (p < end && *p == '/') { t->close = true; p++; }
    const char *start = p;
    while (p < end && !space(*p) && *p != '>' && *p != '/') p++;
    if (p == start || p - start > 128) return false;
    t->name = (Span){start, (size_t)(p - start)};
    while (p < end) {
        while (p < end && space(*p)) p++;
        if (p == end) break;
        if (*p == '/') { t->empty = true; p++; }
        if (p < end && *p == '>') { *pos = p + 1; return !t->close || !t->empty; }
        if (t->empty || t->close) return false;
        start = p;
        while (p < end && !space(*p) && *p != '=' && *p != '>') p++;
        Span key = {start, (size_t)(p - start)};
        while (p < end && space(*p)) p++;
        if (!key.n || p == end || *p++ != '=') return false;
        while (p < end && space(*p)) p++;
        if (p == end || (*p != '"' && *p != '\'')) return false;
        char quote = *p++;
        start = p;
        p = memchr(p, quote, (size_t)(end - p));
        if (!p) return false;
        Span value = {start, (size_t)(p - start)};
        if (is(key, "href")) t->href = value;
        if (is(key, "rel")) t->relation = value;
        if (is(key, "url")) t->image = value;
        p++;
    }
    return false;
}

static bool starts(const char *p, const char *end, const char *token)
{
    size_t n = strlen(token);
    return (size_t)(end - p) >= n && !memcmp(p, token, n);
}

static const char *until(const char *p, const char *end, const char *token)
{
    while (p < end && !starts(p, end, token)) p++;
    return p == end ? NULL : p;
}

static const char *preamble(const char *p, const char *end)
{
    if (starts(p, end, "\xef\xbb\xbf")) p += 3;
    for (;;) {
        while (p < end && space(*p)) p++;
        bool comment = starts(p, end, "<!--");
        if (!comment && !starts(p, end, "<?")) return p;
        p = until(p, end, comment ? "-->" : "?>");
        if (!p) return end;
        p += comment ? 3 : 2;
    }
}

bool feed_xml_root(const unsigned char *data, size_t length)
{
    if (!data || !length) return false;
    const char *p = (const char *)data, *end = p + length;
    p = preamble(p, end);
    Tag root;
    return p < end && *p == '<' && next_tag(&p, end, &root) && !root.close
        && (is(root.name, "rss") || is(root.name, "feed") || is(root.name, "rdf:RDF"));
}

static size_t entity(Span s, unsigned char bytes[4], size_t *used)
{
    const char *semi = memchr(s.s, ';', s.n < 14 ? s.n : 14);
    if (!semi) return 0;
    Span name = {s.s, (size_t)(semi - s.s)};
    *used = name.n + 1;
    unsigned v = 0;
    if (is(name, "amp")) v = '&';
    else if (is(name, "lt")) v = '<';
    else if (is(name, "gt")) v = '>';
    else if (is(name, "quot")) v = '"';
    else if (is(name, "apos")) v = '\'';
    else if (is(name, "nbsp")) v = ' ';
    else if (name.n && name.s[0] == '#') {
        unsigned base = name.n > 1 && name.s[1] == 'x' ? 16 : 10;
        for (size_t i = base == 16 ? 2 : 1; i < name.n; i++) {
            int c = tolower((unsigned char)name.s[i]);
            unsigned digit = c >= '0' && c <= '9' ? (unsigned)(c - '0')
                : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10) : 16;
            if (digit >= base || v > (0x10ffffu - digit) / base) return 0;
            v = v * base + digit;
        }
    }
    return v ? tilefinch_utf8_encode(v, bytes) : 0;
}

/* A clipped title is fine, a clipped address must never become a link. */
static bool append(char *dst, size_t cap, Span src, bool decode)
{
    size_t n = strlen(dst);
    while (src.n) {
        unsigned char bytes[4] = {(unsigned char)*src.s};
        size_t take = 1, width = 1;
        if (decode && bytes[0] == '&') {
            width = entity((Span){src.s + 1, src.n - 1}, bytes, &take);
            take++;
            if (!width) { take = width = 1; bytes[0] = '&'; }
        }
        if (width >= cap - n) {
            dst[tilefinch_utf8_complete_prefix(dst, n)] = 0;
            return false;
        }
        memcpy(dst + n, bytes, width);
        n += width;
        src.s += take;
        src.n -= take;
    }
    dst[n] = 0;
    return true;
}

typedef struct {
    char *html;
    size_t used, limit;
    uint16_t skip, next;
    char name[192], title[320], link[1536], image[768], summary[320], date[80];
    char discussion[512];
    bool discussion_label;
    unsigned count;
    int64_t newest;
    bool invalid_link;
} Writer;

#define HTML_LIMIT (64u * 1024u)
static bool put(Writer *w, const char *s)
{
    size_t n = strlen(s);
    if (n >= w->limit - w->used) return false;
    memcpy(w->html + w->used, s, n + 1);
    w->used += n;
    return true;
}

static bool escape(Writer *w, const char *s)
{
    for (; *s; s++) {
        const char *replacement = *s == '&' ? "&amp;" : *s == '<' ? "&lt;"
            : *s == '>' ? "&gt;" : *s == '"' ? "&quot;" : NULL;
        if (replacement) { if (!put(w, replacement)) return false; }
        else {
            if (w->used >= w->limit - 1) return false;
            w->html[w->used++] = *s;
        }
    }
    w->html[w->used] = 0;
    return true;
}

static void clean(char *text)
{
    char *out = text;
    bool gap = false;
    for (char *p = text; *p; p++) {
        if (*p == '<' && (isalpha((unsigned char)p[1]) || p[1] == '/')) {
            char *end = strchr(p, '>');
            if (!end) break;
            p = end;
            gap = true;
        } else if (space(*p)) gap = true;
        else {
            if (gap && out != text) *out++ = ' ';
            gap = false;
            *out++ = *p;
        }
    }
    *out = 0;
}

static int64_t published(const char *s)
{
    int64_t when = 0;
    unsigned year, month, day;
    if (sscanf(s, "%4u-%2u-%2u", &year, &month, &day) == 3
        && month && month <= 12 && day && day <= 31 && year <= 9999) {
        char date[40];
        snprintf(date, sizeof(date), "%02u %.3s %04u 00:00:00 GMT", day,
                 &"JanFebMarAprMayJunJulAugSepOctNovDec"[(month - 1) * 3], year);
        (void) browser_cookie_parse_date(date, strlen(date), &when);
    } else (void) browser_cookie_parse_date(s, strlen(s), &when);
    return when;
}

static bool address(const char *base, char *s, char *out)
{
    Span a = trim((Span){s, strlen(s)});
    if (!a.n || *a.s == '#') return false;
    s[(a.s - s) + a.n] = 0;
    return tilefinch_url_resolve(base, a.s, out, TILEFINCH_URL_SERIALIZED_LIMIT)
        && !fetch_origin_blocked(out);
}

static bool entry(Writer *w, const char *url)
{
    char target[TILEFINCH_URL_SERIALIZED_LIMIT];
    clean(w->title);
    clean(w->summary);
    /* RSS allows a description instead of a title. Make that text the
       link itself, rather than discarding the post or repeating it. */
    if (!w->title[0] && w->summary[0]) {
        strcpy(w->title, w->summary);
        w->summary[0] = 0;
    }
    if (!w->title[0] || w->invalid_link || !address(url, w->link, target)) return true;
    if (w->skip) { w->skip--; return true; }
    /* Look ahead to a usable entry, not merely another item tag. */
    if (w->count == 40) return false;
    if (!w->count) {
        clean(w->name);
        if (!put(w, "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
            "<style>body{font:15px sans-serif;margin:8px;color:#202b38;background:white}"
            "h1{font-size:19px;margin:4px 0}article{padding:8px 0;border-top:1px solid #ccd4df;overflow:hidden}"
            "a{font-size:16px;font-weight:bold;color:#124f88}p{margin:4px 0}"
            "small{display:block;margin-top:3px;color:#526479}"
            "img{float:right;margin-left:8px;object-fit:cover}</style><title>")
            || !escape(w, w->name) || !put(w, "</title><h1>")
            || !escape(w, w->name[0] ? w->name : "Feed") || !put(w, "</h1>")) return false;
    }
    if (!put(w, "<article><a href=\"") || !escape(w, target) || !put(w, "\">")) return false;
    if (w->image[0] && address(url, w->image, target)
        && (!put(w, "<img loading=lazy width=88 height=56 alt='' src=\"")
            || !escape(w, target) || !put(w, "\">"))) return false;
    if (!escape(w, w->title) || !put(w, "</a>")) return false;
    if (strlen(w->summary) > 180) {
        size_t end = tilefinch_utf8_complete_prefix(w->summary, 177);
        strcpy(w->summary + end, "…");
    }
    if (w->summary[0] && strcmp(w->summary, w->title)) {
        if (w->discussion_label && address(url, w->discussion, target)) {
            if (!put(w, "<p><a href=\"") || !escape(w, target) || !put(w, "\">")
                || !escape(w, w->summary) || !put(w, "</a></p>")) return false;
        } else if (!put(w, "<p>") || !escape(w, w->summary) || !put(w, "</p>")) return false;
    }
    if (w->date[0]) {
        int64_t date = published(w->date);
        if (date > w->newest) w->newest = date;
        if (!put(w, "<small>") || !escape(w, w->date) || !put(w, "</small>")) return false;
    }
    if (!put(w, "</article>")) return false;
    w->count++;
    return true;
}

/* Spend the excerpt budget on visible text, not image attributes or
   formatting. Both escaped HTML and CDATA occur in real feeds. Nothing
   from the excerpt becomes markup when the result is emitted. */
static void excerpt(Writer *w, Span value, bool decode)
{
    size_t n = strlen(w->summary);
    if (n >= sizeof(w->summary) - 1) return;
    bool gap = n && space(w->summary[n - 1]);
    if (gap) n--;
    const char *p = value.s, *end = p + value.n;
    while (p < end && n < sizeof(w->summary) - 1) {
        bool encoded = decode && starts(p, end, "&lt;");
        const char *tag = encoded ? p + 4 : *p == '<' ? p + 1 : end;
        if (tag < end && (isalpha((unsigned char)*tag) || *tag == '/' || *tag == '!')) {
            const char *stop = until(tag, end, encoded ? "&gt;" : ">");
            if (!stop) break;
            /* Block tags separate words. Inline tags need no extra space
               before punctuation or in the middle of a word. */
            if (tag < stop && *tag == '/') tag++;
            const char *name_end = tag;
            while (name_end < stop && isalnum((unsigned char)*name_end)) name_end++;
            Span name = {tag, (size_t)(name_end - tag)};
            if (is(name, "p") || is(name, "br") || is(name, "div") || is(name, "li")
                || is(name, "section") || is(name, "blockquote")) gap = true;
            p = stop + (encoded ? 4 : 1);
            continue;
        }
        unsigned char bytes[4] = {(unsigned char)*p};
        size_t take = 1, width = 1;
        if (*p == '&') {
            width = entity((Span){p + 1, (size_t)(end - p - 1)}, bytes, &take);
            take++;
            if (!width) { width = take = 1; bytes[0] = '&'; }
            else if (decode && width == 1 && bytes[0] == '&' && take == 5) {
                /* One XML layer around one HTML layer, e.g. &amp;amp;.
                   Don't recurse or decode addresses twice. */
                size_t nested = 0;
                size_t decoded = entity((Span){p + take,
                    (size_t)(end - p) - take}, bytes, &nested);
                if (decoded) { width = decoded; take += nested; }
            }
        }
        p += take;
        if (width == 1 && space((char)bytes[0])) { gap = true; continue; }
        if (n && gap) w->summary[n++] = ' ';
        gap = false;
        if (width >= sizeof(w->summary) - n) break;
        memcpy(w->summary + n, bytes, width);
        n += width;
    }
    if (gap && n && n < sizeof(w->summary)-1) w->summary[n++] = ' ';
    w->summary[tilefinch_utf8_complete_prefix(w->summary, n)] = 0;
}

static void field(Writer *w, Span tag, Span value, bool decode, bool item)
{
    if (!value.n) return;
    if (is(tag, "title")) {
        if (item) append(w->title, sizeof(w->title), value, decode);
        else append(w->name, sizeof(w->name), value, decode);
    } else if (item) {
        if (is(tag, "link"))
            w->invalid_link |= !append(w->link, sizeof(w->link), value, decode);
        else if (is(tag, "comments")) {
            if (!append(w->discussion, sizeof(w->discussion), value, decode))
                w->discussion[0] = 0;
        } else if (is(tag, "description") || is(tag, "summary")) {
            /* Some feeds supply only a discussion link in the description.
               Reuse its caption only for an exact, explicit RSS comments URL. */
            Span text = trim(value);
            if (!decode && text.n && !w->summary[0] && *text.s == '<') {
                const char *p = text.s, *end = p + text.n;
                Tag a;
                if (next_tag(&p, end, &a) && is(a.name, "a") && a.href.n
                    && a.href.n == strlen(w->discussion)
                    && !memcmp(a.href.s, w->discussion, a.href.n)
                    && end - p >= 4 && until(p, end, "<") == end - 4
                    && starts(end - 4, end, "</a>")) w->discussion_label = true;
            }
            excerpt(w, value, decode);
        } else if (is(tag, "content:encoded") || is(tag, "content")) {
            if (!w->summary[0] || !strcmp(w->summary, "...") || !strcmp(w->summary, "…")) {
                w->summary[0] = 0;
                excerpt(w, value, decode);
            }
        } else if (is(tag, "pubDate") || is(tag, "dc:date") || is(tag, "published")
                 || is(tag, "updated")) {
            if (!w->date[0]) append(w->date, sizeof(w->date), trim(value), decode);
        }
    }
}

static bool convert(Writer *w, const char *url, const char *p, const char *end)
{
    Span stack[32];
    size_t depth = 0, item = 0;
    p = preamble(p, end);
    while (p < end) {
        bool cdata = starts(p, end, "<![CDATA[");
        if (*p != '<' || cdata) {
            if (cdata) p += 9;
            const char *stop = until(p, end, cdata ? "]]>" : "<");
            if (!stop) return false;
            Span value = {p, (size_t)(stop - p)};
            if (depth && (item ? depth == item + 1 : depth <= 3))
                field(w, stack[depth-1], value, !cdata, item != 0);
            else if (item && depth > item + 1 && is(stack[item], "summary"))
                excerpt(w, value, !cdata);
            p = stop + (cdata ? 3 : 0);
            continue;
        }
        if (starts(p, end, "<!--") || starts(p, end, "<?")) {
            p = preamble(p, end);
            continue;
        }
        Tag tag;
        if (!next_tag(&p, end, &tag)) return false;
        if (!tag.close) {
            if (depth >= sizeof(stack)/sizeof(stack[0])) return false;
            stack[depth++] = tag.name;
            if (!item && ((depth == 3 && is(stack[1], "channel") && is(tag.name, "item"))
                    || (depth == 2 && (is(tag.name, "entry") || is(tag.name, "item"))))) {
                item = depth;
                w->title[0] = w->link[0] = w->date[0] = w->image[0] = w->summary[0] = 0;
                w->invalid_link = w->discussion_label = false;
                w->discussion[0] = 0;
            } else if (item && depth == item + 1) {
                if (is(tag.name, "link") && tag.href.n
                    && (!tag.relation.n || is(tag.relation, "alternate")) && !w->link[0])
                    field(w, tag.name, tag.href, true, true);
                if (is(tag.name, "media:thumbnail") && tag.image.n && !w->image[0]
                    && !append(w->image, sizeof(w->image), tag.image, true)) w->image[0] = 0;
            }
            if (!tag.empty) continue;
        }
        if (!depth || stack[depth-1].n != tag.name.n
            || memcmp(stack[depth-1].s, tag.name.s, tag.name.n)) return false;
        if (item && depth > item + 1 && is(stack[item], "summary")
            && (is(tag.name, "p") || is(tag.name, "div") || is(tag.name, "br")
                || is(tag.name, "li")))
            excerpt(w, (Span){" ", 1}, false);
        if (item == depth) {
            size_t saved = w->used;
            if (!entry(w, url)) {
                /* A markup-budget cutoff also resumes at this whole entry. */
                if (!w->count) return false;
                w->used = saved;
                w->limit = HTML_LIMIT;
                w->next += w->count;
                return put(w, "<article style='text-align:center'><a href='#more' data-feed-more>")
#ifdef TILEFINCH_LIBRARY
                    && escape(w, "Load more")
#else
                    && escape(w, tilefinch_ui_text("Load more"))
#endif
                    && put(w, "</a></article>");
            }
            item = 0;
        }
        if (--depth == 0) return preamble(p, end) == end && w->count != 0;
    }
    return false;
}

char *feed_render(Budget *budget, const char *url, const unsigned char *data,
                  size_t length, int64_t now, bool automatic)
{
    uint16_t next;
    return feed_render_page(budget, url, data, length, now, automatic, 0, &next);
}

char *feed_render_page(Budget *budget, const char *url, const unsigned char *data,
                       size_t length, int64_t now, bool automatic,
                       uint16_t first, uint16_t *next)
{
    if (!next) return NULL;
    *next = 0;
    if (!budget || !url || length > FEED_VIEW_BYTES || !feed_xml_root(data, length)
        || memchr(data, 0, length)) return NULL;
    Writer *w = budget_calloc(budget, 1, sizeof(*w));
    if (!w) return NULL;
    w->limit = HTML_LIMIT - 512; /* reserve the translated continuation link */
    w->skip = w->next = first;
    char *html = w->html = budget_malloc(budget, HTML_LIMIT);
    const char *start = (const char *)data;
    if (html && (!convert(w, url, start, start + length)
        || (automatic && w->newest > 0 && now > w->newest
            && now - w->newest > 30 * 86400))) {
        budget_free(budget, html);
        html = NULL;
    }
    if (html && w->next != first) *next = w->next;
    budget_free(budget, w);
    return html;
}
