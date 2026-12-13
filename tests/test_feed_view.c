#include "tilefinch/browser_engine.h"
#include "tilefinch/browser_profile.h"
#include "../src/psp_ui_menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "feed check %d: %s\n", \
    __LINE__, #test); return 1; } } while (0)
#define HOME "https://press.test/"
#define FEED HOME "headlines"
#define LINK "<link rel=alternate type='application/rss+xml' href='/headlines' title='Stories'>"
#define LIST "<html><head>" LINK "</head><body>Original listing</body></html>"
#define STORY "<item><title>Another headline</title><link>/other</link>" \
    "<description>Story text with enough words to take up some space.</description></item>"
#define RSS "<?xml version='1.0'?><rss version='2.0'><channel><title>Daily</title>" \
    "<item><title>Snow &amp; ice</title><link>/weather?a=1&amp;b=2</link>" \
    "<description><![CDATA[<b>Forecast</b> <img src=x>]]></description></item>" \
    STORY STORY STORY STORY STORY STORY STORY STORY \
    "<item><title>More</title><link>/next</link></item></channel></rss>"

static int parser(void)
{
    Budget b;
    budget_init(&b, 1024 * 1024);
    CHECK(budget_install_lexbor(&b));
    char *html = feed_render(&b, FEED, (const unsigned char *)RSS, strlen(RSS), 0, false);
    CHECK(html && strstr(html, "Snow &amp; ice") && strstr(html, "Forecast")
        && !strstr(html, "src=x") && strstr(html, HOME "weather?a=1&amp;b=2"));
    budget_free(&b, html);
    const char *atom = "<feed xmlns='http://www.w3.org/2005/Atom'><title>Blog</title>"
        "<entry><title>One &#x2605;</title><link rel='self' href='/self'/>"
        "<link href='entry' rel='alternate'/><updated>2020-04-05T00:00:00Z</updated>"
        "</entry></feed>";
    CHECK(!feed_render(&b, HOME, (const unsigned char *)atom, strlen(atom), 1800000000, true));
    html = feed_render(&b, HOME, (const unsigned char *)atom, strlen(atom), 1800000000, false);
    CHECK(html && strstr(html, HOME "entry") && strstr(html, "One ★") && !strstr(html, "/self"));
    budget_free(&b, html);
    const char *bad[] = {"<feed/>", "<rss><channel></rss>", "<!DOCTYPE x><feed/>",
        "<feed><entry><title>Test</title><link href='javascript:alert(1)'/></entry></feed>",
        "<html><title>Not a feed</title></html>"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); i++)
        CHECK(!feed_render(&b, HOME, (const unsigned char *)bad[i], strlen(bad[i]), 0, false));
    for (unsigned i = 0; i < 2; i++) {
        budget_inject_failure_after(&b, i);
        CHECK(!feed_render(&b, HOME, (const unsigned char *)RSS, strlen(RSS), 0, false));
        budget_clear_failure_injection(&b);
        CHECK(!b.current);
    }
    PocDocument doc = {0};
    const char *page = LINK "<link rel=alternate type='application/atom+xml' title='Posts' href='two'>";
    CHECK(document_parse(&doc, &b, page, strlen(page), 64));
    FeedChoices choices;
    char url[TILEFINCH_URL_SERIALIZED_LIMIT];
    feed_discover(&doc, HOME, &choices, 1, url);
    CHECK(choices.listing && choices.count == 2 && !strcmp(url, HOME "two")
        && !strcmp(choices.label[1], "Posts"));
    feed_discover(&doc, HOME "article/123", &choices, 0, url);
    CHECK(!choices.listing && !strcmp(url, FEED));
    feed_discover(&doc, HOME "?q=abc", &choices, 0, url);
    CHECK(!choices.listing);
    document_destroy(&doc);
    CHECK(budget_uninstall_lexbor(&b) && !b.current);
    return 0;
}

static int publisher_formats(void)
{
    Budget b;
    budget_init(&b, 1024 * 1024);
    CHECK(budget_install_lexbor(&b));
    PocDocument doc = {0};
    const char *page = "<html><head></head><body><style></style>" LINK "<main>Headlines</main>";
    CHECK(document_parse(&doc, &b, page, strlen(page), 64));
    FeedChoices choices;
    char url[TILEFINCH_URL_SERIALIZED_LIMIT];
    feed_discover(&doc, HOME, &choices, 0, url);
    CHECK(choices.count == 1 && !choices.listing && !strcmp(url, FEED));
    document_destroy(&doc);
    const char *rss = "<rss><channel><title>Daily</title>"
        "<item><link>/post</link><description>Title-free post&#10;with text.</description></item>"
        "<item><link>/blank</link></item>"
        "<item><title>Story</title><link>/story</link><description>...</description>"
        "<content:encoded><![CDATA[<p>It&#8217;s here &amp; safe.</p>]]></content:encoded></item>"
        "<item><title>Forum</title><link>/external</link><comments>/discussion</comments>"
        "<description><![CDATA[<a href='/discussion'>Discuss</a>]]></description></item>"
        "</channel></rss>";
    char *html = feed_render(&b, HOME, (const unsigned char *)rss, strlen(rss), 0, false);
    CHECK(html && strstr(html, "Title-free post with text.</a>") && !strstr(html, "/blank"));
    CHECK(strstr(html, "It’s here &amp; safe.") && !strstr(html, "<p>...</p>"));
    CHECK(strstr(html, "href=\"" HOME "discussion\">Discuss</a>"));
    budget_free(&b, html);
    char atom[3000], large[1200];
    memset(large, 'x', sizeof(large)-1);
    large[sizeof(large)-1] = 0;
    snprintf(atom, sizeof(atom), "<feed><entry><title>First</title><link href='/first'/>"
        "<summary type='html'>&lt;div class='%s'&gt;Actual text &amp;amp; "
        "&lt;b&gt;more&lt;/b&gt;.&lt;/div&gt;</summary></entry>"
        "<entry><title>Second</title><link href='/second'/>"
        "<summary type='xhtml'><div><p>See <b>this</b> first.</p><p>Then that.</p></div></summary>"
        "</entry></feed>", large);
    html = feed_render(&b, HOME, (const unsigned char *)atom, strlen(atom), 0, false);
    CHECK(html && strstr(html, "Actual text &amp; more.") && !strstr(html, "xxxxx"));
    CHECK(strstr(html, "See this first. Then that."));
    budget_free(&b, html);
    CHECK(budget_uninstall_lexbor(&b) && !b.current);
    return 0;
}

static int settings(const char *dir)
{
    Budget b;
    budget_init(&b, 4 * 1024 * 1024);
    char path[256];
    snprintf(path, sizeof(path), "%s/profile", dir);
    TilefinchSettings *p = browser_profile_create(&b);
    CHECK(p && tilefinch_settings_feed_mode(p, HOME) == FEED_AVAILABLE);
    CHECK(tilefinch_settings_image_mode(p, HOME) == PAGE_IMAGES_AUTO);
    CHECK(tilefinch_settings_set_image_mode(p, NULL, PAGE_IMAGES_MANUAL));
    CHECK(tilefinch_settings_set_image_mode(p, HOME, PAGE_IMAGES_AUTO));
    CHECK(tilefinch_settings_set_feed_mode(p, NULL, FEED_PREFER));
    CHECK(tilefinch_settings_set_feed_mode(p, HOME, FEED_OFF));
    CHECK(tilefinch_settings_save(p, path));
    browser_profile_destroy(p);
    p = browser_profile_create(&b);
    CHECK(tilefinch_settings_load(p, path));
    CHECK(tilefinch_settings_image_mode(p, FEED) == PAGE_IMAGES_AUTO);
    CHECK(tilefinch_settings_image_mode(p, "https://other.test/") == PAGE_IMAGES_MANUAL);
    CHECK(tilefinch_settings_feed_mode(p, FEED) == FEED_OFF);
    CHECK(tilefinch_settings_feed_mode(p, "https://other.test/") == FEED_PREFER);
    for (unsigned i = 0; i < 7; i++) {
        char site[64];
        snprintf(site, sizeof(site), "https://site%u.test/", i);
        CHECK(tilefinch_settings_set_feed_mode(p, site, FEED_AVAILABLE));
    }
    CHECK(!tilefinch_settings_set_feed_mode(p, "https://extra.test/", FEED_OFF));
    CHECK(tilefinch_settings_feed_mode(p, HOME) == FEED_OFF);
    CHECK(tilefinch_settings_reset_site_permissions(p, HOME));
    CHECK(tilefinch_settings_image_mode(p, HOME) == PAGE_IMAGES_MANUAL);
    CHECK(tilefinch_settings_set_feed_mode(p, "https://extra.test/", FEED_OFF));
    CHECK(tilefinch_settings_feed_mode(p, FEED) == FEED_PREFER);
    browser_profile_destroy(p);
    unlink(path);
    CHECK(!b.current);
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.feed_count = 2;
    ui.menu_selection = (uint8_t)(psp_ui_page_tools_count(&ui)-1);
    PspUiIntent intent = {0};
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_OPEN_FEED && intent.list_index == 1);
    ui.screen = PSP_UI_SCREEN_FAILURE_RECOVERY;
    ui.failure_recovery_heavy = true;
    ui.menu_selection = 0;
    intent = (PspUiIntent){0};
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_NONE && ui.screen == PSP_UI_SCREEN_PAGE_TOOLS
          && ui.menu_selection == psp_ui_page_tools_count(&ui) - 2);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_OPEN_FEED && !intent.list_index);
    return 0;
}

static bool record(const char *dir, unsigned i, const char *url, const char *mime,
                   const char *body)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%04u.body", dir, i);
    FILE *f = fopen(path, "wb");
    if (!f || fputs(body, f) < 0 || fclose(f)) return false;
    snprintf(path, sizeof(path), "%s/%04u.meta", dir, i);
    f = fopen(path, "wb");
    return f && fprintf(f, "psp-http-trace=1\nmethod=GET\nurl=%s\nsuccess=1\n"
        "async-delay-pumps=0\nexternal-cancel=0\ntransport-timeout=0\nerror=\n"
        "status=200\nlength=%zu\neffective-url=%s\ncontent-type=%s\netag=\n"
        "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\nserver=\n"
        "cf-ray=\nset-cookie-count=0\n", url, strlen(body), url, mime) > 0 && fclose(f)==0;
}

static bool finish(BrowserEngine *e)
{
    for (unsigned i = 0; i < 2000 && browser_engine_navigation_pending(e); i++)
        browser_engine_pump_navigation(e, NULL);
    if (browser_engine_navigation_status(e) == BROWSER_NAVIGATION_JOB_SUCCEEDED) return true;
    fprintf(stderr, "feed load: %s\n", browser_engine_last_error(e));
    return false;
}

static void long_feed(char *xml, size_t size, unsigned count)
{
    size_t used = (size_t)snprintf(xml, size, "<rss><channel><title>Daily</title>");
    for (unsigned i = 1; i <= count; i++) {
        used += (size_t)snprintf(xml + used, size - used,
            "<item><title>Story %03u</title><link>/%u</link></item>%s", i, i,
            i == 40 ? "<item><title>No address</title></item>" : "");
    }
    snprintf(xml + used, size - used, "</channel></rss>");
}

static size_t link_nodes(const NavigationPage *page)
{
    size_t count = 0;
    for (size_t i = 0; i < page->layout.link_count; i++)
        if (!i || page->layout.links[i].node != page->layout.links[i-1].node) count++;
    return count;
}

static int large_atom_entries(void)
{
    /* Escaping explodes the markup before forty entries. The partially
       written entry belongs to the next page, including its title. */
    char xml[24576], text[300];
    memset(text, '&', sizeof(text)-1);
    text[sizeof(text)-1] = 0;
    size_t used = (size_t)snprintf(xml, sizeof(xml), "<feed>");
    for (unsigned i = 1; i <= 40; i++) {
        int n = snprintf(xml + used, sizeof(xml) - used,
            "<entry><title>Post %02u <![CDATA[%s]]></title><link href='/%u'/>"
            "<summary><![CDATA[%.170s]]></summary></entry>", i, text, i, text);
        CHECK(n > 0 && (size_t)n < sizeof(xml) - used);
        used += (size_t)n;
    }
    strcpy(xml + used, "</feed>");
    Budget b;
    budget_init(&b, 128 * 1024);
    uint16_t next = 0;
    char *html = feed_render_page(&b, FEED, (const unsigned char *)xml, strlen(xml),
                                  0, false, 0, &next);
    CHECK(html && next > 0 && next < 40 && strstr(html, "Load more"));
    char title[32];
    snprintf(title, sizeof(title), "Post %02u", (unsigned)next + 1);
    CHECK(!strstr(html, title));
    budget_free(&b, html);
    html = feed_render_page(&b, FEED, (const unsigned char *)xml, strlen(xml),
                            0, false, next, &next);
    CHECK(html && !next && strstr(html, title) && strstr(html, "Post 40")
          && !strstr(html, "Load more"));
    budget_free(&b, html);
    CHECK(!b.current);
    return 0;
}

static int pagination(const char *dir)
{
    char xml[8192], path[256], error[256] = "";
    Budget b;
    budget_init(&b, 256 * 1024);
    long_feed(xml, sizeof(xml), 40);
    char *html = feed_render(&b, FEED, (const unsigned char *)xml, strlen(xml), 0, false);
    CHECK(html && strstr(html, "Story 040") && !strstr(html, "Load more"));
    budget_free(&b, html);
    long_feed(xml, sizeof(xml), 81);
    html = feed_render(&b, FEED, (const unsigned char *)xml, strlen(xml), 0, false);
    CHECK(html && strstr(html, "Load more") && !strstr(html, "Story 041"));
    budget_free(&b, html);
    CHECK(!b.current);
    /* Strict replay: moving between batches, even after a cancellation,
       must not send another request. Returning from a story may reload XML. */
    CHECK(record(dir, 0, FEED, "application/rss+xml", xml));
    CHECK(record(dir, 1, HOME "81", "text/html", "<p>Details</p>"));
    CHECK(record(dir, 2, FEED, "application/rss+xml", xml));
    snprintf(path, sizeof(path), "%s/trace.meta", dir);
    FILE *f = fopen(path, "wb");
    CHECK(f && fputs("psp-http-trace-clock=1\norigin-ms=1700000000000\n"
                     "capture-complete=yes\nrecord-count=3\n", f) >= 0 && !fclose(f));
    BrowserConfig config;
    browser_config_init(&config, NULL);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    BrowserEngine *e = browser_engine_create(&config, error, sizeof(error));
    CHECK(e && fetch_trace_replay_begin(dir, error, sizeof(error)));
    NavigationSession *nav = browser_engine_navigation(e);
    CHECK(browser_engine_begin_navigation_url(e, FEED, 524288, 5000, true) && finish(e));
    BrowserViewSnapshot before, after;
    ControllerAction action;
    for (int page = 0; page < 2; page++) {
        CHECK(link_nodes(&nav->page) == 41);
        for (int i = 0; i < 41; i++) CHECK(browser_engine_focus_move(e, true));
        CHECK(browser_engine_view_snapshot(e, &before) && before.has_focus && before.scroll_y > 0);
        CHECK(browser_engine_activate(e, &action));
        CHECK(action.feed_more == 40 * (page + 1));
        CHECK(browser_engine_begin_navigation_action(e, &action, 524288, 5000));
        browser_engine_cancel_navigation(e, "cancel local page");
        CHECK(browser_engine_navigation_status(e) == BROWSER_NAVIGATION_JOB_CANCELLED);
        CHECK(browser_engine_feed_active(e) && link_nodes(&nav->page) == 41);
        CHECK(browser_engine_activate(e, &action));
        CHECK(browser_engine_begin_navigation_action(e, &action, 524288, 5000) && finish(e));
        CHECK(browser_engine_view_snapshot(e, &after) && after.scroll_y == 0);
        const char *text = document_body_text(&nav->page.document);
        CHECK(browser_engine_feed_active(e) && !strcmp(nav->page.document_url, FEED));
        CHECK(text && strstr(text, page ? "Story 081" : "Story 041")
              && !strstr(text, page ? "Story 080" : "Story 040"));
    }
    CHECK(link_nodes(&nav->page) == 1 && browser_engine_focus_move(e, true));
    CHECK(browser_engine_activate(e, &action) && !strcmp(action.url, HOME "81"));
    CHECK(browser_engine_begin_navigation_action(e, &action, 524288, 5000) && finish(e));
    CHECK(!browser_engine_feed_active(e));
    CHECK(browser_engine_begin_navigation_history(e, false, 524288, 5000) && finish(e));
    CHECK(link_nodes(&nav->page) == 1);
    CHECK(browser_engine_begin_navigation_history(e, false, 524288, 5000) && finish(e));
    CHECK(browser_engine_view_snapshot(e, &after) && after.has_focus
          && before.scroll_y == after.scroll_y && before.focus_y == after.focus_y);
    CHECK(strstr(document_body_text(&nav->page.document), "Story 041"));
    CHECK(browser_engine_begin_navigation_history(e, true, 524288, 5000) && finish(e));
    CHECK(link_nodes(&nav->page) == 1);
    CHECK(browser_engine_history_move(e, false) && browser_engine_history_move(e, false));
    CHECK(strstr(document_body_text(&nav->page.document), "Story 001"));
    CHECK(browser_engine_activate(e, &action) && action.feed_more == 40);
    CHECK(browser_engine_execute_action(e, &action, 524288, 5000));
    CHECK(strstr(document_body_text(&nav->page.document), "Story 041"));
    CHECK(!browser_engine_begin_navigation_action(e, &action, 524288, 5000));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(e));
    browser_engine_destroy(e);
    return 0; /* journey reuses and removes these records */
}

static int page_tools(void)
{
    const char html[] = "<h1>Intro</h1><h2>One</h2><h2>Two</h2><h2>Three</h2>"
        "<h2>Four</h2><h2>Five</h2><h2>Six</h2><h2>Seven</h2><h2>Eight</h2>";
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    char error[256] = "";
    BrowserEngine *e = browser_engine_create(&config, error, sizeof(error));
    CHECK(e && browser_engine_commit_html(e, HOME, html, sizeof(html) - 1, true));
    PspUiState ui;
    psp_ui_init(&ui);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.page_tools = browser_engine_page_tools(e, true);
    CHECK(ui.page_tools->outline && ui.page_tools->outline->count == 9);
    ui.outline_checked = true;
    ui.images_manual = true;
    ui.feed_count = 2;
    ui.menu_selection = (uint8_t)(psp_ui_page_tools_count(&ui) - 2);
    PspUiIntent intent = {0};
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent) && ui.outline_open);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_RIGHT, &intent) && ui.outline_selection == 7);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CANCEL, &intent) && !ui.outline_open);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent) && ui.outline_open);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_UP, &intent) && ui.outline_selection == 8);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_JUMP_HEADING && intent.list_index == 8);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.menu_selection = (uint8_t)(psp_ui_page_tools_count(&ui) - 1);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_LOAD_IMAGES);
    CHECK(browser_engine_commit_html(e, HOME "next", html, sizeof(html)-1, true));
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.page_tools = browser_engine_page_tools(e, false);
    ui.feed_count = 0;
    ui.menu_selection = (uint8_t)(psp_ui_page_tools_count(&ui) - 1);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent) && ui.history_open);
    CHECK(ui.outline_selection == 1);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CANCEL, &intent) && !ui.history_open);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent) && ui.history_open);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_UP, &intent) && ui.outline_selection == 0);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_PICK_HISTORY && intent.list_index == 0);
    ui.screen = PSP_UI_SCREEN_PAGE_TOOLS;
    ui.resume_percent = 51;
    ui.menu_selection = (uint8_t)(psp_ui_page_tools_count(&ui) - 1);
    CHECK(psp_ui_menu_update(&ui, PSP_UI_BUTTON_CONFIRM, &intent));
    CHECK(intent.action == PSP_UI_ACTION_RESUME_READING);
    CHECK(browser_engine_shutdown(e));
    browser_engine_destroy(e);
    return 0;
}

static int journey(const char *dir)
{
    char path[256], error[256] = "";
    CHECK(record(dir, 0, HOME, "text/html", LIST));
    CHECK(record(dir, 1, FEED, "application/rss+xml", RSS));
    CHECK(record(dir, 2, HOME "next", "text/html", "<p>Story</p>" LINK));
    CHECK(record(dir, 3, FEED, "text/plain", RSS));
    CHECK(record(dir, 4, HOME "next", "text/html", "<p>Story</p>"));
    CHECK(record(dir, 5, FEED, "application/rss+xml", "<rss></rss>"));
    CHECK(record(dir, 6, HOME, "text/html", LIST));
    CHECK(record(dir, 7, FEED, "text/plain", RSS));
    CHECK(record(dir, 8, HOME, "text/html", LIST));
    CHECK(record(dir, 9, HOME "direct", "text/xml", RSS));
    CHECK(record(dir, 10, HOME "other.xml", "application/xml", "<doc>Plain XML</doc>"));
    CHECK(record(dir, 11, HOME "news", "text/html", LIST));
    CHECK(record(dir, 12, FEED, "application/rss+xml", "<rss><channel><item>"
        "<title>Old</title><link>/old</link><pubDate>Mon, 01 Jan 2001 00:00:00 GMT</pubDate>"
        "</item></channel></rss>"));
    CHECK(record(dir, 13, HOME "blog", "text/html",
        LINK "<link rel=alternate type='application/atom+xml' href='/two' title='Posts'>"));
    CHECK(record(dir, 14, HOME "two", "text/plain", RSS));
    CHECK(record(dir, 15, HOME "two", "text/plain", RSS));
    snprintf(path, sizeof(path), "%s/trace.meta", dir);
    FILE *f = fopen(path, "wb");
    CHECK(f && fputs("psp-http-trace-clock=1\norigin-ms=1700000000000\n"
                     "capture-complete=yes\nrecord-count=16\n", f) >= 0 && !fclose(f));
    BrowserConfig config;
    browser_config_init(&config, NULL);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    BrowserEngine *e = browser_engine_create(&config, error, sizeof(error));
    CHECK(e && fetch_trace_replay_begin(dir, error, sizeof(error)));
    browser_engine_prefer_feed(e, true);
    NavigationSession *nav = browser_engine_navigation(e);
    CHECK(browser_engine_begin_navigation_url(e, HOME, 524288, 5000, true) && finish(e));
    const char *text = document_body_text(&nav->page.document);
    CHECK(browser_engine_feed_active(e) && text && strstr(text, "Snow"));
    CHECK(browser_engine_feed_original(e) && !strcmp(browser_engine_feed_original(e), HOME));
    BrowserViewSnapshot before, after;
    for (unsigned i = 0; i < 8; i++) CHECK(browser_engine_focus_move(e, true));
    CHECK(browser_engine_view_snapshot(e, &before) && before.has_focus && before.scroll_y > 0);
    CHECK(browser_engine_begin_navigation_url(e, HOME "next", 524288, 5000, true) && finish(e));
    CHECK(!nav->page.document.feed_view);
    CHECK(browser_engine_begin_navigation_history(e, false, 524288, 5000) && finish(e));
    CHECK(nav->page.document.feed_view);
    CHECK(browser_engine_view_snapshot(e, &after) && after.has_focus
          && before.scroll_y == after.scroll_y && before.focus_y == after.focus_y);
    CHECK(browser_engine_begin_navigation_url(e, HOME "next", 524288, 5000, true) && finish(e));
    CHECK(browser_engine_begin_navigation_url(e, HOME, 524288, 5000, true) && finish(e));
    text = document_body_text(&nav->page.document);
    CHECK(!browser_engine_feed_active(e) && text && strstr(text, "Original listing"));
    CHECK(browser_engine_feed_choices(e)->count == 1);
    CHECK(browser_engine_open_feed(e, 0, 524288, 5000) && finish(e));
    CHECK(browser_engine_feed_active(e));
    CHECK(browser_engine_open_feed(e, 0, 524288, 5000) && finish(e));
    CHECK(!browser_engine_feed_active(e) && !strcmp(nav->page.document_url, HOME));
    browser_engine_prefer_feed(e, false);
    CHECK(browser_engine_begin_navigation_url(e, HOME "direct", 524288, 5000, true) && finish(e));
    CHECK(browser_engine_feed_active(e) && !browser_engine_feed_original(e));
    CHECK(browser_engine_begin_navigation_url(e, HOME "other.xml", 524288, 5000, true) && finish(e));
    CHECK(!browser_engine_feed_active(e));
    text = document_body_text(&nav->page.document);
    CHECK(text && strstr(text, "Plain XML"));
    browser_engine_prefer_feed(e, true);
    CHECK(browser_engine_begin_navigation_url(e, HOME "news", 524288, 5000, true) && finish(e));
    CHECK(!browser_engine_feed_active(e) && !strcmp(nav->page.document_url, HOME "news"));
    CHECK(browser_engine_begin_navigation_url(e, HOME "blog", 524288, 5000, true) && finish(e));
    CHECK(browser_engine_feed_choices(e)->count == 2 && !browser_engine_feed_active(e));
    CHECK(browser_engine_open_feed(e, 1, 524288, 5000) && finish(e));
    CHECK(browser_engine_feed_active(e) && !strcmp(nav->page.document_url, HOME "two"));
    CHECK(browser_engine_begin_navigation_url(e, HOME "two", 524288, 5000, false) && finish(e));
    CHECK(browser_engine_feed_active(e));
    CHECK(browser_engine_begin_navigation_url(e, HOME "blog", 524288, 5000, true));
    browser_engine_cancel_navigation(e, "cancel test");
    CHECK(!browser_engine_navigation_pending(e)
          && browser_engine_navigation_status(e) == BROWSER_NAVIGATION_JOB_CANCELLED);
    CHECK(browser_engine_feed_active(e));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(e));
    browser_engine_destroy(e);
    unlink(path);
    for (unsigned i = 0; i < 16; i++) {
        snprintf(path, sizeof(path), "%s/%04u.body", dir, i);
        unlink(path);
        snprintf(path, sizeof(path), "%s/%04u.meta", dir, i);
        unlink(path);
    }
    return 0;
}

int main(void)
{
    char dir[] = "/tmp/tilefinch-feed-XXXXXX";
    CHECK(mkdtemp(dir));
    CHECK(parser() == 0);
    CHECK(publisher_formats() == 0);
    CHECK(settings(dir) == 0);
    CHECK(large_atom_entries() == 0);
    CHECK(pagination(dir) == 0);
    CHECK(page_tools() == 0);
    CHECK(journey(dir) == 0);
    CHECK(rmdir(dir) == 0);
    return 0;
}
