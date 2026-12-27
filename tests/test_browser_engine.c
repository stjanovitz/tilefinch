#include "browser_engine_test_support.h"
#include "tilefinch/page_find.h"
#include "tilefinch/browser_turn.h"
#include "tilefinch/app_provider.h"
#include "bootstrap_resident_probe.h"
#include "../src/tilefinch_test_faults.h"
#include "../src/psp_navigation_watchdog.h"
#include "../src/page_captions.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/media_candidates.h"
#include "tilefinch/platform.h"
#include "tilefinch/preview_policy.h"
#include "tilefinch/budget_quickjs.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/user_agent.h"
#include "tilefinch/youtube_lite.h"
#include "tilefinch/youtube_resolver.h"
#include "tilefinch/browser_policy.h"
#include "tilefinch/psp_basic_fallback.h"
#include "tilefinch/psp_network.h"
#include "tilefinch/psp_ui.h"
#include "tilefinch/psp_ui_settings.h"
#include "tilefinch/psp_input_page_media.h"
#include "../src/media_access_internal.h"
#include "tilefinch/youtube_adapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *read_test_file(const char *path, size_t *length)
{
    if (length != NULL) *length = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        return NULL;
    }
    long end = ftell(file);
    if (end < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *data = malloc((size_t) end + 1u);
    if (data == NULL
        || fread(data, 1, (size_t) end, file) != (size_t) end) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    data[end] = '\0';
    if (length != NULL) *length = (size_t) end;
    return data;
}

static bool write_large_youtube_replay_configured(
    char directory[128], size_t *body_length, const char *url,
    bool include_identity)
{
    static const char identity[] =
        "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\","
        "\"VISITOR_DATA\":\"fixture-visitor\"});</script>";
    static const char prefix[] =
        "<!doctype html><script>var ytInitialData = '{";
    static const char contents[] =
        "\"contents\":[{\"videoRenderer\":{\"title\":{\"runs\":[{\"text\":"
        "\"Ratchet Video\"}]},\"videoId\":\"abc_DEF-123\"}},"
        "{\"videoRenderer\":{\"title\":{\"runs\":[{\"text\":"
        "\"Second Ratchet Video\"}]},\"videoId\":\"def_GHI-456\"}},"
        "{\"videoRenderer\":{\"title\":{\"runs\":[{\"text\":"
        "\"Third Ratchet Video\"}]},\"videoId\":\"TFTEST00003\"}},"
        "{\"videoRenderer\":{\"title\":{\"runs\":[{\"text\":"
        "\"Fourth Ratchet Video\"}]},\"videoId\":\"TFTEST00004\"}},"
        "{\"padding\":\"";
    static const char suffix[] = "\"}]}'</script>";
    static const char watch_header[] =
        "\"videoDescriptionHeaderRenderer\":{\"views\":{\"runs\":[{\"text\":\"23 views\"}]}},";
    static const char watch_metadata[] =
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{"
        "\"videoId\":\"TFTEST00001\",\"title\":\"Watch fixture\","
        "\"shortDescription\":\"Full description retained unchanged.\","
        "\"lengthSeconds\":\"19\"},\"microformat\":{"
        "\"playerMicroformatRenderer\":{\"publishDate\":\"2005-04-23\"}}};</script>";
    bool watch = strstr(url, "/watch?") != NULL;
    snprintf(directory, 128, "/tmp/tilefinch-youtube-large-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *body = fopen(path, "wb");
    size_t target = 768u * 1024u;
    size_t identity_length = include_identity ? sizeof(identity) - 1u : 0;
    size_t header_length = watch ? sizeof(watch_header) - 1u : 0;
    size_t metadata_length = watch ? sizeof(watch_metadata) - 1u : 0;
    bool ok = body != NULL
        && fwrite(identity, 1, identity_length, body) == identity_length
        && fwrite(prefix, 1, sizeof(prefix) - 1u, body)
               == sizeof(prefix) - 1u
        && fwrite(watch_header, 1, header_length, body) == header_length
        && fwrite(contents, 1, sizeof(contents) - 1u, body) == sizeof(contents) - 1u;
    char padding[4096];
    memset(padding, 'a', sizeof(padding));
    size_t padding_length =
        target - identity_length - (sizeof(prefix) - 1u) - (sizeof(contents) - 1u)
        - (sizeof(suffix) - 1u) - header_length - metadata_length;
    for (size_t written = 0; ok && written < padding_length;) {
        size_t amount = padding_length - written;
        if (amount > sizeof(padding)) amount = sizeof(padding);
        ok = fwrite(padding, 1, amount, body) == amount;
        written += amount;
    }
    ok = ok && fwrite(suffix, 1, sizeof(suffix) - 1u, body)
                   == sizeof(suffix) - 1u
        && fwrite(watch_metadata, 1, metadata_length, body) == metadata_length
        && fclose(body) == 0;
    if (!ok) return false;
    *body_length = target;

    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    FILE *meta = fopen(path, "wb");
    ok = meta != NULL && fprintf(
        meta,
        "psp-http-trace=1\nmethod=GET\n"
        "url=%s\n"
        "success=1\nasync-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nerror=\nstatus=200\nlength=%zu\n"
        "effective-url=%s\n"
        "content-type=text/html; charset=utf-8\netag=\nlast-modified=\n"
        "cf-mitigated=\naccept-ch=\ncritical-ch=\nserver=fixture-youtube\n"
        "cf-ray=\nset-cookie-count=0\n",
        url, target, url) > 0 && fclose(meta) == 0;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    return trace != NULL && fprintf(
        trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\n"
               "capture-complete=yes\nrecord-count=1\n") > 0
        && fclose(trace) == 0;
}

static bool write_large_youtube_replay(char directory[128], size_t *body_length)
{
    return write_large_youtube_replay_configured(directory, body_length,
        "https://m.youtube.com/results?search_query=ratchet", false);
}

static void remove_large_youtube_replay(const char *directory)
{
    char path[256];
    static const char *const files[] = {
        "0000.body", "0000.meta", "trace.meta"
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
}

static bool write_document_replay(
    char directory[128], const char *url, const char *html,
    size_t html_length, long status, const char *cf_mitigated)
{
    snprintf(directory, 128, "/tmp/tilefinch-document-replay-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *body = fopen(path, "wb");
    bool ok = body != NULL
        && fwrite(html, 1, html_length, body) == html_length
        && fclose(body) == 0;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    FILE *meta = ok ? fopen(path, "wb") : NULL;
    ok = meta != NULL && fprintf(
        meta,
        "psp-http-trace=1\nmethod=GET\nurl=%s\n"
        "success=1\nasync-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nerror=\nstatus=%ld\nlength=%zu\n"
        "effective-url=%s\n"
        "content-type=text/html; charset=utf-8\netag=\nlast-modified=\n"
        "cf-mitigated=%s\naccept-ch=\ncritical-ch=\nserver=cloudflare\n"
        "cf-ray=\nset-cookie-count=0\n",
        url, status, html_length, url, cf_mitigated) > 0
        && fclose(meta) == 0;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    return trace != NULL && fprintf(
        trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\n"
               "capture-complete=yes\nrecord-count=1\n") > 0
        && fclose(trace) == 0;
}

/* One classic no-cors script response for a response-keyed replay. Typed
   resources need a v10 record: an older one cannot show that no security
   header was dropped, so its script is refused a grant. */
static bool write_script_replay(char directory[128], const char *url,
                                const char *source, size_t length)
{
    snprintf(directory, 128, "/tmp/tilefinch-script-replay-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++) {
        hash ^= (unsigned char) source[i];
        hash *= UINT64_C(1099511628211);
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *body = fopen(path, "wb");
    bool ok = body != NULL && fwrite(source, 1, length, body) == length
        && fclose(body) == 0;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    FILE *meta = ok ? fopen(path, "wb") : NULL;
    ok = meta != NULL && fprintf(
        meta,
        "psp-http-trace=10\ncookie-values=redacted\n"
        "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=1\n"
        "async-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nredirect-origin-tainted=0\nerror=\n"
        "request-body-length=0\nrequest-body-hash=cbf29ce484222325\n"
        "request-content-type=\n"
        "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
        "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
        "request-allow-http-errors=1\nrequest-enforce-cors=0\n"
        "request-redirect-same-origin-only=0\n"
        "request-cors-cached-response-validated=0\n"
        "request-if-none-match=\nrequest-if-modified-since=\n"
        "request-referer=\nrequest-origin=\nrequest-accept=\n"
        "request-sec-fetch-dest=\nrequest-sec-fetch-mode=\n"
        "request-sec-fetch-site=\n"
        "request-send-client-hints=0\nrequest-client-hint-tokens=\n"
        "request-client-hint-origin=\nrequest-send-low-client-hints=1\n"
        "request-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
        "request-user-agent=" TILEFINCH_BROWSER_USER_AGENT "\n"
        "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
        "request-credential-origin=\nrequest-initiator-url=\n"
        "request-referrer-source=\nrequest-referrer-policy=\n"
        "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
        "effective-url=%s\ncontent-type=text/javascript\netag=\n"
        "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
        "server=fixture\ncf-ray=\n"
        "response-referrer-policy-metadata-valid=1\n"
        "response-referrer-policy-present=0\nresponse-referrer-policy=\n"
        "response-security-headers-truncated=0\n"
        "response-header-count=1\nset-cookie-count=0\n"
        "response-header-0=content-type: text/javascript\n",
        url, url, length, (unsigned long long) hash, url) > 0
        && fclose(meta) == 0;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    return trace != NULL
        && fprintf(trace, "psp-http-trace-clock=1\norigin-ms=1000\n") > 0
        && fclose(trace) == 0;
}

static bool write_history_form_replay(
    char directory[128], const char *html, size_t html_length,
    const char *effective_url)
{
    snprintf(directory, 128, "/tmp/tilefinch-history-form-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *body = fopen(path, "wb");
    bool ok = body != NULL
        && fwrite(html, 1, html_length, body) == html_length
        && fclose(body) == 0;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    FILE *meta = ok ? fopen(path, "wb") : NULL;
    ok = meta != NULL && fprintf(
        meta,
        "psp-http-trace=1\nmethod=GET\n"
        "url=https://history-form.test/search\n"
        "success=1\nasync-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nerror=\nstatus=200\nlength=%zu\n"
        "effective-url=%s\n"
        "content-type=text/html; charset=utf-8\netag=\nlast-modified=\n"
        "cf-mitigated=\naccept-ch=\ncritical-ch=\nserver=fixture\n"
        "cf-ray=\nset-cookie-count=0\n",
        html_length, effective_url) > 0 && fclose(meta) == 0;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    return trace != NULL && fprintf(
        trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\n"
               "capture-complete=yes\nrecord-count=1\n") > 0
        && fclose(trace) == 0;
}

typedef struct {
    size_t events;
    uint64_t last_sequence;
    TilefinchDiagnosticCode last_code;
    char last_name[TILEFINCH_DIAGNOSTIC_NAME_LIMIT];
    bool valid;
} DiagnosticProbe;

static void capture_diagnostic(void *opaque,
                               const TilefinchDiagnosticEvent *event)
{
    DiagnosticProbe *probe = opaque;
    if (probe == NULL || event == NULL) return;
    if (event->sequence <= probe->last_sequence) probe->valid = false;
    probe->events++;
    probe->last_sequence = event->sequence;
    probe->last_code = event->code;
    snprintf(probe->last_name, sizeof(probe->last_name), "%s", event->name);
}

uint64_t frame_checksum(const uint16_t *pixels, size_t pixel_count)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < pixel_count; i++) {
        hash ^= pixels[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

typedef struct {
    size_t calls;
    uint64_t last_checksum;
} ProvisionalPresentProbe;

static bool capture_provisional_present(
    void *context, const uint16_t *pixels, size_t width,
    size_t height, size_t stride_pixels)
{
    ProvisionalPresentProbe *probe = context;
    if (probe == NULL || pixels == NULL || width == 0 || height == 0
        || stride_pixels != width || width > SIZE_MAX / height) {
        return false;
    }
    probe->calls++;
    probe->last_checksum = frame_checksum(pixels, width * height);
    return true;
}

#include "suites/youtube_page_data.inc"
#include "suites/youtube_page_builder.inc"
#include "suites/browser_engine_lifecycle.inc"
#include "suites/browser_engine_navigation.inc"
#include "suites/browser_engine_layout_jump.inc"
#include "suites/browser_engine_page_behaviour.inc"
#include "suites/browser_engine_adapters.inc"
#include "suites/youtube_provider_costs.inc"
#include "suites/youtube_login_journey.inc"
#include "suites/youtube_navigation_journey.inc"
#include "suites/youtube_playlist_handoff.inc"
#include "suites/youtube_memory_journey.inc"
#include "suites/youtube_watch_next.inc"
#include "suites/browser_engine_teardown.inc"
#include "suites/browser_engine_dynamic_map.inc"
#include "suites/browser_engine_focus.inc"
#include "suites/browser_engine_hover.inc"

static int test_event_completion(void)
{
    static const char html[] =
        "<!doctype html><form id=f><input id=i><button id=b>Submit</button>"
        "</form><div id=space style='height:2400px'>test</div><p>end</p>"
        "<script>const log=[];"
        "document.addEventListener('beforeinput',e=>{"
        "log.push('input');e.preventDefault();Promise.resolve().then(()=>{"
        "log.push('edit');document.getElementById('space').style.height='850px';"
        "window.scrollTo(0,1300)})});"
        "document.addEventListener('submit',e=>{"
        "log.push('submit');e.preventDefault();Promise.resolve().then(()=>{"
        "log.push('sent');window.scrollTo(0,120)})});"
        "document.addEventListener('replace',()=>{"
        "document.getElementById('space').innerHTML='<p>new</p>'});</script>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine && browser_engine_commit_html(engine,
        "https://controls.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *input = actionable_find_id(&nav->page.document, "i");
    lxb_dom_node_t *form = actionable_find_id(&nav->page.document, "f");
    lxb_dom_node_t *button = actionable_find_id(&nav->page.document, "b");
    CHECK(input && form && button && navigation_complete_layout_sync(nav));
    CHECK(viewport_max_scroll_css(&nav->viewport, nav->page.layout.height) > 1300);
    CHECK(navigation_dispatch_node_input_event(
        nav, input, "beforeinput", "x", "insertText", "", -1));
    CHECK(nav->page.script_result.last_event_cancelled);
    int maximum = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    int pending = 0;
    CHECK(maximum > 120 && maximum < 1300);
    CHECK(navigation_current(nav)->scroll_y == maximum);
    CHECK(!script_runtime_consume_scroll(nav->page.runtime, &pending));
    size_t entries = nav->page.script_result.event_dispatches_entered;
    CHECK(navigation_dispatch_node_submit_event(nav, form, button));
    CHECK(nav->page.script_result.last_event_cancelled
          && nav->page.script_result.event_dispatch_entered
          && nav->page.script_result.event_dispatches_entered == entries + 1);
    CHECK(navigation_current(nav)->scroll_y == 120);
    CHECK(!script_runtime_consume_scroll(nav->page.runtime, &pending));
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=log.join('/')", "<completion>", &result));
    CHECK(strcmp(result.summary, "input/edit/submit/sent") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "let exits=0; document.getElementById('b').onclick=e=>{"
        "e.preventDefault();e.target.requestFullscreen()};"
        "document.addEventListener('fullscreenchange',()=>{"
        "if(!document.fullscreenElement){++exits;"
        "Promise.resolve().then(()=>window.scrollTo(0,70))}})",
        "<fullscreen-events>", &result));
    CHECK(navigation_dispatch_node_activation(nav, button)
          && browser_engine_page_fullscreen_active(engine));
    CHECK(browser_engine_exit_page_fullscreen(engine)
          && !browser_engine_page_fullscreen_active(engine));
    int exit_scroll = navigation_current(nav)->scroll_y;
    CHECK(navigation_dispatch_node_activation(nav, button)
          && browser_engine_page_fullscreen_active(engine));
    CHECK(browser_engine_set_page_visibility(engine, false));
    browser_engine_suspend_page_presentations(engine);
    CHECK(!browser_engine_page_fullscreen_active(engine));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=String(exits)", "<suspended>", &result));
    CHECK(strcmp(result.summary, "1") == 0);
    CHECK(browser_engine_set_page_visibility(engine, true));
    for (int tick = 0; tick < 4; tick++)
        CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=String(exits)", "<resumed>", &result));
    CHECK(strcmp(result.summary, "2") == 0);
    CHECK(exit_scroll == 70);

    /* A listener returning normally cannot authorize a default action if
       its mutations could not be published. */
    script_runtime_test_refuse_next_document_refresh();
    CHECK(!script_runtime_dispatch_node(
        nav->page.runtime, button, "replace", &result));
    CHECK(!result.success && result.last_event_cancelled);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    static const char media[] =
        "<!doctype html><video id=v></video><div id=old>original</div>"
        "<script>document.getElementById('v').addEventListener('playing',()=>"
        "Promise.resolve().then(()=>{document.getElementById('old')"
        ".innerHTML='<p>changed</p>'}));</script>";
    engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine && browser_engine_commit_html(engine,
        "https://controls.test/", media, sizeof(media) - 1, true));
    nav = browser_engine_navigation(engine);
    lxb_dom_node_t *video = actionable_find_id(&nav->page.document, "v");
    CHECK(video != NULL);
    long handle = script_runtime_node_handle(nav->page.runtime, video);
    CHECK(handle > 0);
    script_runtime_test_refuse_next_document_refresh();
    CHECK(!browser_engine_update_media_state(
        engine, handle, SCRIPT_MEDIA_STATE_PLAYING, 1, 30));
    CHECK(!nav->page.loaded && nav->page.layout.count == 0
          && strstr(nav->last_error, "refresh mutated DOM") != NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

#include "device_view_fixture.h"

static int test_page_arrow_default_action(void)
{
    static const char html[] =
        "<!doctype html><style>button{width:70px;height:30px}</style>"
        "<button id=a>A</button><button id=b>B</button>"
        "<script>const events=[];"
        "for (const type of ['keydown','keyup','keypress']) "
        "document.addEventListener(type,e=>{"
        "if(e.isTrusted)events.push([type,e.key,e.code,e.keyCode,e.target.id].join(':'));"
        "if(type==='keydown'&&events.length===1)e.preventDefault();"
        "if(type==='keyup')e.preventDefault();"
        "});</script>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    TilefinchView *view = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(view);
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://controls.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(bounded_focus_engine_focused(engine, "a"));
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(!ui.page_arrow_keys);
    CHECK(psp_ui_dispatch_directional_input(view, &ui, TILEFINCH_RIGHT));
    CHECK(bounded_focus_engine_focused(engine, "b"));
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=String(events.length)", "<default-focus>", &result)
        && strcmp(result.summary, "0") == 0);
    CHECK(browser_engine_focus_move(engine, false));
    CHECK(bounded_focus_engine_focused(engine, "a"));
    ui.page_arrow_keys = true;
    CHECK(psp_ui_dispatch_directional_input(view, &ui, TILEFINCH_RIGHT));
    CHECK(bounded_focus_engine_focused(engine, "a"));
    /* keyup cancellation is not a cancellation of the focus default. */
    CHECK(psp_ui_dispatch_directional_input(view, &ui, TILEFINCH_RIGHT));
    CHECK(bounded_focus_engine_focused(engine, "b"));
    ui.page_arrow_keys = false;
    CHECK(psp_ui_dispatch_directional_input(view, &ui, TILEFINCH_LEFT));
    CHECK(bounded_focus_engine_focused(engine, "a"));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=events.join('/')", "<arrow-events>", &result));
    CHECK(strcmp(result.summary,
        "keydown:ArrowRight:ArrowRight:39:a/keyup:ArrowRight:ArrowRight:39:a/"
        "keydown:ArrowRight:ArrowRight:39:a/keyup:ArrowRight:ArrowRight:39:a") == 0);
    CHECK(tilefinch_view_destroy(view));
    return 0;
}

static bool refuse_history_load(BrowserEngine *engine, const char *url,
                                const char *title, void *context)
{
    (void)engine; (void)url; (void)title;
    (*(int *)context)++;
    return false;
}

static int test_tab_picker(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    char error[256] = "", url[NAVIGATION_URL_LIMIT];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char html[] = "<title>Article</title><p style='height:1700px'>Text</p>";
    const char *first = "https://outline.test/";
    CHECK(engine && browser_engine_commit_html(engine, first, html, sizeof(html)-1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(!browser_engine_page_tools(engine, false)->history);
    CHECK(navigation_set_scroll(nav, 310));
    ReadingPosition mark = browser_engine_reading_position(engine);
    CHECK(mark.key && mark.y == 310 && mark.maximum > mark.y);
    CHECK(navigation_commit_same_document_url(nav, "https://outline.test/#two"));
    CHECK(navigation_set_scroll(nav, 610));
    CHECK(navigation_commit_same_document_url(nav, "https://outline.test/#three"));
    CHECK(navigation_set_scroll(nav, 910));
    const PageOutline *list = browser_engine_page_tools(engine, false)->history;
    CHECK(list && list->count == 3 && list->current == 2);
    bool local = false;
    CHECK(browser_engine_history_pick(engine, 0, url, sizeof(url), &local) == -2
          && local && !strcmp(first, url));
    CHECK(!browser_engine_history_pick(engine, 0, url, 2, &local) && !local);
    CHECK(!browser_engine_history_pick(engine, 3, url, sizeof(url), NULL));
    CHECK(browser_engine_begin_history_by(engine, -2, 524288, 5000));
    CHECK(nav->history_index == 0 && navigation_current(nav)->scroll_y == 310);
    CHECK(!browser_engine_history_pick(engine, 2, url, sizeof(url), NULL));
    CHECK(browser_engine_page_tools(engine, false)->history->current == 0);
    CHECK(browser_engine_history_pick(engine, 2, url, sizeof(url), NULL) == 2);
    CHECK(browser_engine_begin_history_by(engine, 2, 524288, 5000));
    CHECK(nav->history_index == 2 && nav->history_count == 3 && navigation_current(nav)->scroll_y == 910);
    CHECK(browser_engine_resume_reading(engine, mark));
    CHECK(navigation_current(nav)->scroll_y == 310);
    CHECK(browser_engine_outline_back(engine) && navigation_current(nav)->scroll_y == 910);
    CHECK(browser_engine_commit_html(engine, "https://outline.test/other", html, sizeof(html)-1, true));
    CHECK(!browser_engine_resume_reading(engine, mark));
    CHECK(browser_engine_page_tools(engine, false)->history->current == 3);
    CHECK(browser_engine_history_pick(engine, 0, url, sizeof(url), &local) == -3 && !local);
    int calls = 0;
    CHECK(browser_engine_open_local_by(engine, -3, first, false, refuse_history_load, &calls)
          == BROWSER_HISTORY_OPEN_FAILED);
    CHECK(calls == 1 && nav->history_index == 3);
    CHECK(!browser_engine_begin_history_by(engine, -4, 524288, 5000));
    CHECK(browser_engine_begin_history_by(engine, -3, 524288, 5000));
    browser_engine_cancel_navigation(engine, "picker cancelled before transfer");
    CHECK(nav->history_index == 3 && nav->history_count == 4);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_outline(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char html[] =
        "<div style='position:fixed;top:0;left:0;width:100%;height:40px;"
        "background:red'>Header</div>"
        "<h1>First <em>part</em></h1><nav><h2>Menu</h2></nav>"
        "<h2 hidden>Hidden</h2><h2 style='display:none'>Gone</h2>"
        "<p style='height:800px'>text</p><div role=heading aria-level=3>"
        "Next   section</div><p style='height:600px'>more</p>";
    CHECK(engine && browser_engine_commit_html(engine,
        "https://outline.test/", html, sizeof(html) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    const PageOutline *list = browser_engine_page_outline(engine);
    CHECK(list && list->count == 2 && list->current == 0);
    CHECK(!strcmp(list->rows[0].text, "First part"));
    CHECK(!strcmp(list->rows[1].text, "Next section") && list->rows[1].level == 3);
    CHECK(!browser_engine_jump_to_heading(engine, 2));
    CHECK(browser_engine_jump_to_heading(engine, 1));
    CHECK(navigation_current(nav)->scroll_y > 500);
    CHECK(navigation_current(nav)->scroll_y == list->rows[1].y - 40);
    CHECK(browser_engine_page_outline(engine)->current == 1);
    CHECK(browser_engine_outline_back(engine));
    CHECK(navigation_current(nav)->scroll_y == 0);
    CHECK(!browser_engine_outline_back(engine));
    CHECK(browser_engine_commit_html(engine, "https://outline.test/2",
        html, sizeof(html) - 1, true));
    CHECK(!browser_engine_jump_to_heading(engine, 1));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--outline-only"))) {
        CHECK(test_outline() == 0);
        CHECK(test_tab_picker() == 0);
        CHECK(test_page_images_on_demand() == 0);
        if (argc == 2) return test_reader_activation_freezes_exact_native_root();
    }
    if (argc == 2 && strcmp(argv[1], "--event-completion-only") == 0)
        return test_event_completion();
    if (argc == 2 && strcmp(argv[1], "--page-arrows-only") == 0)
        return test_page_arrow_default_action();
    if (argc == 2 && strcmp(argv[1], "--canvas-limits-only") == 0)
        return test_embedder_canvas_2d_limits(false)
            || test_embedder_canvas_2d_limits(true);
    if (argc == 2 && strcmp(argv[1], "--dynamic-map-only") == 0)
        return test_dynamic_map_surface() || test_pointer_transparent_map_layer()
            || test_hidden_layer_passes_presses();
    if (argc == 2 && strcmp(argv[1], "--hover-only") == 0)
        return test_hover();
    if (argc == 2 && strcmp(argv[1], "--scroll-after-growth-only") == 0)
        return test_scroll_after_document_growth();
    if (argc == 2 && strcmp(argv[1], "--layout-jump-only") == 0)
        return test_layout_jump();
    if (argc == 2 && strcmp(argv[1], "--page-behaviour-only") == 0)
        return test_page_behaviour();
    if (argc == 2 && strcmp(argv[1], "--page-work-only") == 0) {
        CHECK(test_scheduled_page_paint() == 0);
        return test_deferred_script_navigation();
    }
    if (argc == 2 && strcmp(argv[1], "--scroll-noop-only") == 0)
        return test_scroll_noop_reports_unchanged();
    if (argc == 2 && strcmp(argv[1], "--reader-screen-only") == 0) {
        CHECK(test_reader_screen_masthead() == 0);
        CHECK(test_reader_screen_masthead_night() == 0);
        CHECK(test_reader_screen_masthead_share_lifetimes() == 0);
        CHECK(test_reader_screen_text_first() == 0);
        CHECK(test_provisional_preview_retries_and_refreshes(false, true)
              == 0);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--preview-follow-only") == 0) {
        CHECK(test_preview_scrolls_ahead_during_load(false) == 0);
        CHECK(test_preview_scrolls_ahead_during_load(true) == 0);
        CHECK(test_preview_rests_between_extensions() == 0);
        CHECK(test_preview_rest_waits_for_style_preparation() == 0);
        CHECK(test_preview_waits_out_style_run() == 0);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--grid-columns-only") == 0)
        return test_computed_grid_columns();
    if (argc == 2 && strcmp(argv[1], "--basic-positions-only") == 0)
        return test_basic_view_keeps_both_positions();
    if (argc == 2 && strcmp(argv[1], "--basic-ux-only") == 0)
        return test_basic_view_focus_reads_visible_controls_in_order()
            || test_basic_view_skip_to_retained_main()
            || test_basic_view_shows_only_working_labelled_actions()
            || test_basic_view_cross_document(false, false, false)
            || test_basic_view_cross_document(true, true, false)
            || test_basic_view_cross_document(false, true, true)
            || test_basic_history_changed_document()
            || test_basic_view_script_shell_notice();
    if (argc == 2 && strcmp(argv[1], "--basic-history-change-only") == 0)
        return test_basic_history_changed_document();
    if (argc == 2 && strcmp(argv[1], "--basic-history-band-only") == 0)
        return test_basic_history_publishes_exact_band();
    if (argc == 2 && strcmp(argv[1], "--basic-skip-only") == 0)
        return test_basic_view_skip_to_retained_main();
    if (argc == 2 && strcmp(argv[1], "--basic-actions-only") == 0)
        return test_basic_view_shows_only_working_labelled_actions();
    if (argc == 2 && strcmp(argv[1], "--basic-recovery-only") == 0) {
        CHECK(test_basic_view_admission_and_presentation() == 0);
        CHECK(test_basic_view_recovery_memory_limited_with_navigation() == 0);
        CHECK(test_basic_view_recovery_live_realm_oom() == 0);
        CHECK(test_basic_view_recovery_compile_refusal() == 0);
        CHECK(test_basic_view_recovery_large_and_hidden_pages() == 0);
        CHECK(test_basic_view_reclaims_script_heap() == 0);
        CHECK(test_reader_switch_reuses_page_stylesheet_responses(true) == 0);
        CHECK(test_basic_view_publishes_exact_first_band() == 0);
        CHECK(test_basic_view_matches_nearest_nonfixed_reading_anchor() == 0);
        CHECK(test_basic_view_restores_only_matching_focus() == 0);
        CHECK(test_basic_view_keeps_both_positions() == 0);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--history-form-only") == 0) {
        CHECK(test_history_restores_bounded_form_state() == 0);
        CHECK(test_history_disclosures_leave_room_for_form_state() == 0);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--form-submission-only") == 0)
        return test_declared_var_and_script_form_submission()
            || test_native_form_submission_sends_script_entries()
            || test_native_form_submission_large_bodies()
            || test_form_submitter_overrides();
    if (argc == 2 && strcmp(argv[1], "--history-step-only") == 0)
        return test_native_history_step_cancels_idle_work()
            || test_native_history_after_cooperative_completion(0u)
            || test_native_history_after_cooperative_completion(1u)
            || test_native_history_after_cooperative_completion(2u);
    if (argc == 2 && strcmp(argv[1], "--page-media-only") == 0)
        return test_page_webvtt()
            || test_page_track_playback()
            || test_page_video_activation()
            || test_page_video_cors_settings()
            || test_page_video_rendition_candidates()
            || test_page_video_script_candidates()
            || test_page_video_data_candidate_activation()
            || test_page_video_prefers_own_video()
            || test_page_video_json_renditions()
            || test_embed_hop_flow()
            || test_embed_hop_draft_stay_keeps_scripts()
            || test_declared_media_card_live_player()
            || test_page_audio_activation();
    if (argc == 2 && strcmp(argv[1], "--script-limits-only") == 0)
        return test_device_defaults() || test_script_limit_derivation();
    if (argc == 2 && strcmp(argv[1], "--page-queries-only") == 0)
        return test_frontend_page_queries_copy_engine_state();
    if (argc == 2 && strcmp(argv[1], "--empty-document-only") == 0)
        return test_empty_native_document();
    if (argc == 2 && strcmp(argv[1], "--media-room-only") == 0)
        return test_media_room_reclaims_page_memory();
    if (argc == 2 && strcmp(argv[1], "--media-card-only") == 0)
        return test_declared_media_card_recovery();
    if (argc == 2 && strcmp(argv[1], "--fixed-images-only") == 0)
        return test_fixed_image_publication();
    if (argc == 2 && strcmp(argv[1], "--fixed-image-repaint-only") == 0)
        return test_deferred_image_relayout_requests_repaint();
    if (argc == 2 && strcmp(argv[1], "--deferred-image-events-only") == 0)
        return test_deferred_image_retry_fires_load();
    if (argc == 2 && strcmp(argv[1], "--youtube-page-data-only") == 0)
        return test_youtube_page_data_carriers()
            || test_youtube_page_data_rejects()
            || test_youtube_page_builder();
    if (argc == 2 && strcmp(argv[1], "--youtube-login-journey") == 0)
        return test_youtube_login_journey() || test_youtube_personalized_home()
            || test_youtube_channel_picker()
            || test_youtube_rating_status_confirmation() || test_youtube_like_action()
            || test_youtube_like_canonical_link()
            || test_youtube_library_actions() || test_youtube_library_native_action();
    if (argc == 2 && strcmp(argv[1], "--youtube-watch-timestamps") == 0)
        return test_youtube_watch_timestamps();
    if (argc == 2 && strcmp(argv[1], "--youtube-channel-picker") == 0)
        return test_youtube_channel_picker();
    if (argc == 2 && strcmp(argv[1], "--youtube-navigation-journey") == 0)
        return test_youtube_header_refresh_keeps_recommendation_focus()
            || test_youtube_refresh_does_not_own_a_later_search_edit()
            || test_youtube_refresh_defers_to_later_browsing()
            || test_youtube_history_reordered_results()
            || test_youtube_history_keeps_duplicate_playlist_occurrence()
            || test_youtube_superseded_search_journey()
            || test_youtube_interrupted_details()
            || test_youtube_results_player_handoff()
            || test_youtube_interrupted_playlist()
            || test_youtube_suggestion_queue()
            || test_youtube_signout_retires_ready_recommendations() || test_youtube_provider_layout_states()
            || test_youtube_system_language()
            || test_youtube_filters_and_chapters() || test_youtube_watch_timestamps();
    if (argc == 2 && strcmp(argv[1], "--youtube-provider-costs-only") == 0)
        return test_youtube_provider_costs();
    if (argc == 2 && strcmp(argv[1], "--youtube-memory-journey-only") == 0)
        return test_youtube_repeated_journey_ownership();
    if (argc == 2 && strcmp(argv[1], "--youtube-watch-next-only") == 0)
        return test_youtube_watch_next_cards() || test_youtube_history_page()
            || test_youtube_watch_commit_defers_avatar();
    if ((argc == 4 || argc == 5)
        && (strcmp(argv[1], "--native-navigation-replay") == 0
            || strcmp(argv[1], "--native-navigation-strict-replay") == 0)) {
        char *end = NULL;
        unsigned long runs = argc == 5 ? strtoul(argv[4], &end, 10) : 1;
        if (runs < 1 || runs > 30 || (argc == 5 && (end == argv[4] || *end))) return 1;
        ProfileReplayMode mode = strcmp(argv[1], "--native-navigation-strict-replay") == 0
            ? PROFILE_REPLAY_NATIVE_STRICT : PROFILE_REPLAY_NATIVE;
        for (unsigned long run = 0; run < runs; run++)
            CHECK(profile_staged_font_replay(argv[2], argv[3], 0, mode, NULL, 0) == 0);
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "--font-staging-replay") == 0)
        return profile_staged_font_replay(argv[2], argv[3], 0, false, NULL, false);
    if (argc == 4 && strcmp(argv[1], "--navigation-staging-replay") == 0)
        return profile_staged_font_replay(argv[2], argv[3], 0, true, NULL, false);
    if (argc == 4 && strcmp(argv[1], "--navigation-settle-replay") == 0)
        return profile_staged_font_replay(argv[2], argv[3], 0, true, NULL, true);
    if (argc == 5 && strcmp(argv[1], "--navigation-settle-replay") == 0) {
        char *end = NULL;
        unsigned long ticks = strtoul(argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || ticks < 2 || ticks > 4096)
            return 1;
        script_runtime_configure_deterministic_replay(true, 7);
        int status = profile_staged_font_replay(
            argv[2], argv[3], 0, true, NULL, (unsigned) ticks);
        script_runtime_configure_deterministic_replay(false, 7);
        return status;
    }
    if (argc == 4 && strcmp(argv[1], "--search-journey-replay") == 0)
        return profile_staged_font_replay(argv[2], argv[3], 0, true, "psp", false);
    if (argc == 5 && (strcmp(argv[1], "--font-interrupt-replay") == 0
            || strcmp(argv[1], "--navigation-interrupt-replay") == 0)) {
        char *end = NULL;
        unsigned long delay = strtoul(argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || delay == 0 || delay > 1000000u)
            return 1;
        return profile_staged_font_replay(argv[2], argv[3], delay,
            strcmp(argv[1], "--navigation-interrupt-replay") == 0, NULL, false);
    }
    if (argc == 2 && strcmp(argv[1], "--font-staging-only") == 0)
        return test_staged_optional_fonts_relayout_before_repaint()
            || test_optional_bold_faces_follow_page_families();
    if (argc == 2 && strcmp(argv[1], "--native-text-sync-only") == 0)
        return test_native_text_sync_does_not_relayout_twice();
    if (argc == 2 && strcmp(argv[1], "--keyboard-done-only") == 0)
        return test_keyboard_done_implicit_submission();
    if (argc == 2 && strcmp(argv[1], "--settings-policy-only") == 0)
        return test_settings_failure_policy_with_engine()
            || test_settings_boot_and_refresh_with_engine();
    if (argc == 2 && strcmp(argv[1], "--youtube-home-only") == 0)
        return test_youtube_initial_tiles_are_coalesced()
            || test_youtube_home_topics_are_lazy()
            || test_youtube_personalized_home();
    if (argc == 2 && strcmp(argv[1], "--youtube-account-actions-only") == 0)
        return test_youtube_resume_metadata() || test_youtube_recent_history()
            || test_youtube_rating_status_confirmation() || test_youtube_like_action()
            || test_youtube_like_canonical_link()
            || test_youtube_library_actions() || test_youtube_library_native_action();
    if (argc == 2 && strcmp(argv[1], "--computed-style-layout-only") == 0)
        return test_geometry_only_callback_skips_style_only_flow()
            || test_focus_paint_geometry_reuse()
            || test_computed_paint_style_does_not_force_layout();
    if (argc == 2 && strcmp(argv[1], "--focus-geometry-only") == 0)
        return test_focus_paint_geometry_reuse();
    if (argc == 2 && strcmp(argv[1], "--geometry-refusal-only") == 0)
        return test_geometry_refusal_not_retried_read_by_read()
            || test_geometry_refusal_gives_up_reuse_cache();
    if (argc == 2 && strcmp(argv[1], "--image-pair-only") == 0)
        return test_deferred_unsized_visible_images_load_first()
            || test_deferred_image_pair_shares_one_flow()
            || test_relayout_image_load_while_deferred_decode_held()
            || test_given_up_deferred_batch_keeps_script_images()
            || test_filtered_page_fixed_images_publish_by_paint()
            || test_full_image_table_gives_far_aliases_up_to_a_scan();
    if (argc == 2 && strcmp(argv[1], "--image-budget-only") == 0)
        return test_spent_image_count_yields_to_the_reader()
            || test_memory_refused_raster_is_fetched_once()
            || test_given_up_image_fetch_is_adopted()
            || test_removed_image_fetch_is_not_requested_again()
            || test_finished_parked_response_is_released()
            || test_svg_limit_recovers_when_its_constraint_changes()
            || test_painted_size_svg_masks_fit_the_decoded_quota()
            || test_svg_decode_limit_waits_for_decoded_bytes();
    if (argc == 2 && strcmp(argv[1], "--geometry-records-only") == 0)
        return test_text_highlight_geometry() || test_computed_style_geometry_records();
    if (argc == 2 && strcmp(argv[1], "--computed-style-values-only") == 0)
        return test_computed_style_resolved_values();
    if (argc == 2 && strcmp(argv[1], "--container-style-only") == 0)
        return test_computed_style_tracks_container_geometry();
    if (argc == 2 && strcmp(argv[1], "--opacity-geometry-only") == 0)
        return test_opacity_geometry_snapshot_reuse();
    if (argc == 2 && strcmp(argv[1], "--late-sheet-pressure-only") == 0)
        return test_stylesheet_admission_takes_reuse_memory();
    if (argc == 2 && strcmp(argv[1], "--attribute-geometry-only") == 0)
        return test_inert_attribute_geometry_snapshot_reuse()
            || test_generated_expression_attribute_invalidates_geometry()
            || test_counter_class_toggle_geometry()
            || test_counter_has_and_appended_style_geometry();
    if (argc == 2 && strcmp(argv[1], "--hidden-geometry-only") == 0)
        return test_hidden_subtree_geometry_snapshot_reuse();
    if (argc == 2 && strcmp(argv[1], "--geometry-proof-only") == 0)
        return test_geometry_read_proofs();
    if (argc == 2 && strcmp(argv[1], "--consulted-bits-only") == 0)
        return test_computed_style_consulted_bits();
    /* The cache checkers' cases, judged by run_invalidation_verify.py. */
    if (argc == 2 && strcmp(argv[1], "--cache-verify") == 0)
        return test_cache_verify_cases();
    if (argc == 2 && strcmp(argv[1], "--head-probe-only") == 0)
        return test_head_probe_style_read_skips_container_layout();
    if (argc == 2 && strcmp(argv[1], "--css-transitions-only") == 0) {
        /* Every test runs, so one failure does not hide another. */
        int failed = test_css_transition_lifecycle();
        failed |= test_transition_snapshot_refusal_releases_arrays();
        failed |= test_transition_timer_exhaustion();
        failed |= test_animation_lifecycle_clock();
        failed |= test_transition_document_listener();
        failed |= test_transition_handler_replacement();
        failed |= test_transition_negative_delay();
        failed |= test_transition_named_colors();
        failed |= test_transition_style_read_baseline();
        failed |= test_transition_watch_scopes();
        failed |= test_transition_listener_discovery_reuse();
        failed |= test_transition_discovery_uses_changed_subtree();
        failed |= test_easing_validation_agreement();
        failed |= test_animate_default_easing();
        failed |= test_long_linear_easing();
        failed |= test_animation_cascade();
        failed |= test_animation_events();
        failed |= test_animation_counts();
        return failed != 0;
    }
    if (argc == 2 && strcmp(argv[1], "--transition-watch-profile") == 0)
        return profile_transition_watch();
    if (argc == 4 && strcmp(argv[1], "--computed-style-dump") == 0)
        return computed_style_dump(argv[2], argv[3], NULL);
    if (argc == 5 && strcmp(argv[1], "--computed-style-golden") == 0)
        return computed_style_dump(argv[2], argv[4], argv[3]);
    if (argc == 2 && strcmp(argv[1], "--embed-hop-draft-only") == 0)
        return test_embed_hop_draft_stay_keeps_scripts();
    if (argc == 2 && strcmp(argv[1], "--failed-dispatch-only") == 0)
        return test_failed_dispatch_in_kept_realm_fails_closed();
    if (argc == 2 && strcmp(argv[1], "--cleanup-drain-only") == 0)
        return test_idle_page_drains_wrapper_cleanups();
    if (argc == 2 && strcmp(argv[1], "--managed-challenge-heap-only") == 0)
        return test_managed_challenge_script_heap();
    if (argc == 2 && strcmp(argv[1], "--inline-refusal-only") == 0)
        return test_streamed_inline_script_refused_while_streaming();
    if (argc == 2 && strcmp(argv[1], "--inline-rewrite-only") == 0)
        return test_streamed_inline_script_rewrites_itself();
    if (argc == 2 && strcmp(argv[1], "--script-lane-only") == 0)
        return test_parser_blocking_script_beside_stuck_loads();
    if (argc == 2 && strcmp(argv[1], "--deferred-startup-only") == 0)
        return test_deferred_startup_journey();
    if (argc == 2 && strcmp(argv[1], "--retired-realm-images-only") == 0)
        return test_retired_realm_keeps_image_queue();
    if (argc == 2 && strcmp(argv[1], "--image-admission-only") == 0)
        return test_deferred_image_admission_yields_to_input();
    if (argc == 2 && strcmp(argv[1], "--cooperate-boundary-only") == 0)
        return test_cooperate_boundary_dispatch()
            || test_cooperate_boundary_phase_names()
            || test_cooperate_boundaries_reach_frontend()
            || test_raster_decode_checkpoints_borrow_render_shell();
    if (argc == 2 && strcmp(argv[1], "--interaction-journey-only") == 0)
        return test_loading_interaction_journey();
    if (argc == 2 && strcmp(argv[1], "--article-layout-pressure-only") == 0)
        return test_streamed_article_keeps_input_on_layout_pressure();
    if (argc == 2 && strcmp(argv[1], "--preview-activation-only") == 0)
        return test_preview_scroll_precedes_autofocus()
            || test_preview_author_replaces_field()
            || test_preview_focus_and_activation();
    if (argc == 2 && strcmp(argv[1], "--text-memory-only") == 0)
        return test_text_content_does_not_retain_scratch();
    if (argc == 2 && strcmp(argv[1], "--script-free-journey-only") == 0)
        return test_script_free_browsing_journey();
    if (argc == 2 && strcmp(argv[1], "--background-interruption-only") == 0)
        return test_background_interruption_journey();
    if (argc == 2 && strcmp(argv[1], "--google-identity-only") == 0)
        return test_google_search_compatibility_adapter()
            || test_google_search_identity()
            || test_google_accounts_identity()
            || test_accounts_password_redirect_chain()
            || test_long_redirect_hop_chain()
            || test_handoff_chain_facts()
            || test_worker_path_response_cookies();
    if (argc == 2 && strcmp(argv[1], "--provider-navigation-only") == 0) {
        return test_cooperative_site_adapter_navigation();
    }
    if (argc == 2 && strcmp(argv[1], "--search-video-journey-only") == 0)
        return test_search_video_journey();
    if (argc == 2 && strcmp(argv[1], "--pointer-search-only") == 0)
        return profile_staged_font_replay(TILEFINCH_TEST_SOURCE_DIR
            "/tests/fixtures/http-pointer-search", "https://search-journey.test/",
            0, true, "psp", false);
    if ((argc == 2 || argc == 3)
        && strcmp(argv[1], "--font-focus-policy-only") == 0) {
        int selected = argc == 3 ? atoi(argv[2]) : 0;
        if (selected < 0 || selected > 3) return 2;
        return ((selected == 0 || selected == 1)
                && test_smart_font_pressure_preempts_startup())
            || ((selected == 0 || selected == 2)
                && test_sibling_focus_retains_unrelated_matches())
            || ((selected == 0 || selected == 3)
                && test_required_rebuild_pressure_keeps_static_document());
    }
    CHECK(test_smart_font_pressure_preempts_startup() == 0);
    CHECK(test_sibling_focus_retains_unrelated_matches() == 0);
    CHECK(test_required_rebuild_pressure_keeps_static_document() == 0);
    CHECK(test_empty_native_document() == 0);
    CHECK(test_media_room_reclaims_page_memory() == 0);
    CHECK(test_page_network_hold_ownership() == 0);
    CHECK(test_device_defaults() == 0);
    CHECK(test_engine_lifecycle() == 0);
    CHECK(profile_staged_font_replay(TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-pointer-search", "https://search-journey.test/",
        0, true, "psp", false) == 0);
    CHECK(test_loading_interaction_journey() == 0);
    CHECK(test_event_completion() == 0);
    CHECK(test_page_arrow_default_action() == 0);
    CHECK(test_dynamic_map_surface() == 0);
    CHECK(test_pointer_transparent_map_layer() == 0);
    CHECK(test_hidden_layer_passes_presses() == 0);
    CHECK(test_text_content_does_not_retain_scratch() == 0);
    CHECK(test_script_focus_adoption() == 0);
    CHECK(test_page_focus() == 0);
    CHECK(test_hover() == 0);
    CHECK(test_fragment_target() == 0);
    CHECK(test_field_value_repaint() == 0);
    CHECK(test_late_script_text_focus_adoption() == 0);
    CHECK(test_boot_window_check_backs_off() == 0);
    CHECK(test_idle_page_drains_wrapper_cleanups() == 0);
    CHECK(test_large_incumbent_realm_retired_for_navigation() == 0);
    CHECK(test_deferred_script_navigation() == 0);
    CHECK(test_textarea_rows_geometry() == 0);
    CHECK(test_scroll_into_view_resolves_margin_math() == 0);
    CHECK(test_computed_style_geometry_records() == 0);
    CHECK(test_computed_style_consulted_bits() == 0);
    CHECK(test_grid_fr_rows_share_after_content() == 0);
    CHECK(test_grid_auto_row_stretch_and_focus_clip() == 0);
    CHECK(test_inset_pseudo_disc() == 0);
    CHECK(test_night_mode_prefers_dark() == 0);
    CHECK(test_scroll_after_document_growth() == 0);
    CHECK(test_declared_var_and_script_form_submission() == 0);
    CHECK(test_native_form_submission_sends_script_entries() == 0);
    CHECK(test_native_form_submission_large_bodies() == 0);
    CHECK(test_form_submitter_overrides() == 0);
    CHECK(test_no_content_navigation_stays() == 0);
    CHECK(test_keyboard_commit_fires_change() == 0);
    CHECK(test_module_dependency_prefetch() == 0);
    CHECK(test_script_free_browsing_journey() == 0);
    CHECK(test_background_interruption_journey() == 0);
    CHECK(test_deferred_startup_journey() == 0);
    CHECK(test_retired_realm_keeps_image_queue() == 0);
    CHECK(test_deferred_image_admission_yields_to_input() == 0);
    CHECK(test_cooperate_boundary_dispatch() == 0);
    CHECK(test_cooperate_boundary_phase_names() == 0);
    CHECK(test_cooperate_boundaries_reach_frontend() == 0);
    CHECK(test_raster_decode_checkpoints_borrow_render_shell() == 0);
    CHECK(test_deferred_image_publication_survives_rebuild() == 0);
    CHECK(test_deferred_unsized_visible_images_load_first() == 0);
    CHECK(test_deferred_image_pair_shares_one_flow() == 0);
    CHECK(test_relayout_image_load_while_deferred_decode_held() == 0);
    CHECK(test_given_up_deferred_batch_keeps_script_images() == 0);
    CHECK(test_filtered_page_fixed_images_publish_by_paint() == 0);
    CHECK(test_positioned_card_images_publish_by_paint() == 0);
    CHECK(test_full_image_table_gives_far_aliases_up_to_a_scan() == 0);
    CHECK(test_spent_image_count_yields_to_the_reader() == 0);
    CHECK(test_memory_refused_raster_is_fetched_once() == 0);
    CHECK(test_given_up_image_fetch_is_adopted() == 0);
    CHECK(test_removed_image_fetch_is_not_requested_again() == 0);
    CHECK(test_finished_parked_response_is_released() == 0);
    CHECK(test_svg_limit_recovers_when_its_constraint_changes() == 0);
    CHECK(test_painted_size_svg_masks_fit_the_decoded_quota() == 0);
    CHECK(test_svg_decode_limit_waits_for_decoded_bytes() == 0);
    CHECK(test_deferred_images_paint_on_oversized_pages() == 0);
    CHECK(test_same_document_and_script_free_defaults() == 0);
    CHECK(test_failed_dispatch_in_kept_realm_fails_closed() == 0);
    CHECK(test_same_document_event_mutations_settle_immediately() == 0);
    CHECK(test_contenteditable_relayout_refusal_preserves_shell() == 0);
    CHECK(test_native_defaults_keep_incumbent() == 0);
    CHECK(test_author_relayout_refusal_retires_shell() == 0);
    CHECK(test_history_restores_bounded_form_state() == 0);
    CHECK(test_history_disclosures_leave_room_for_form_state() == 0);
    CHECK(test_native_history_step_cancels_idle_work() == 0);
    CHECK(test_native_history_after_cooperative_completion(0u) == 0);
    CHECK(test_native_history_after_cooperative_completion(1u) == 0);
    CHECK(test_native_history_after_cooperative_completion(2u) == 0);
    CHECK(test_scheduled_page_paint() == 0);
    CHECK(test_idle_step_order() == 0);
    CHECK(test_script_limit_derivation() == 0);
    CHECK(test_frontend_page_queries_copy_engine_state() == 0);
    CHECK(test_post_mutation_document_refresh_refusal_retires_shell() == 0);
    CHECK(test_page_webvtt() == 0);
    CHECK(test_page_track_playback() == 0);
    CHECK(test_page_video_activation() == 0);
    CHECK(test_page_video_cors_settings() == 0);
    CHECK(test_page_video_rendition_candidates() == 0);
    CHECK(test_page_video_script_candidates() == 0);
    CHECK(test_page_video_data_candidate_activation() == 0);
    CHECK(test_page_video_prefers_own_video() == 0);
    CHECK(test_page_video_json_renditions() == 0);
    CHECK(test_embed_hop_flow() == 0);
    CHECK(test_embed_hop_draft_stay_keeps_scripts() == 0);
    CHECK(test_declared_media_card_live_player() == 0);
    CHECK(test_page_audio_activation() == 0);
    CHECK(test_structured_audio_preview_activation() == 0);
    CHECK(test_nomodule_capability_suppression() == 0);
    CHECK(test_staged_optional_fonts_relayout_before_repaint() == 0);
    CHECK(test_optional_bold_faces_follow_page_families() == 0);
    CHECK(test_native_text_sync_does_not_relayout_twice() == 0);
    CHECK(test_keyboard_done_implicit_submission() == 0);
    CHECK(test_geometry_only_callback_skips_style_only_flow() == 0);
    CHECK(test_focus_paint_geometry_reuse() == 0);
    CHECK(test_computed_paint_style_does_not_force_layout() == 0);
    CHECK(test_computed_grid_columns() == 0);
    CHECK(test_geometry_refusal_not_retried_read_by_read() == 0);
    CHECK(test_geometry_refusal_gives_up_reuse_cache() == 0);
    CHECK(test_computed_style_resolved_values() == 0);
    CHECK(test_computed_style_tracks_container_geometry() == 0);
    CHECK(test_opacity_geometry_snapshot_reuse() == 0);
    CHECK(test_stylesheet_admission_takes_reuse_memory() == 0);
    CHECK(test_inert_attribute_geometry_snapshot_reuse() == 0);
    CHECK(test_hidden_subtree_geometry_snapshot_reuse() == 0);
    CHECK(test_boxless_and_split_element_geometry() == 0);
    CHECK(test_geometry_read_proofs() == 0);
    CHECK(test_generated_expression_attribute_invalidates_geometry() == 0);
    CHECK(test_counter_class_toggle_geometry() == 0);
    CHECK(test_counter_has_and_appended_style_geometry() == 0);
    CHECK(test_head_probe_style_read_skips_container_layout() == 0);
    CHECK(test_inline_style_mutations_skip_stylesheet_rebuild() == 0);
    CHECK(test_transition_clock_bounded() == 0);
    CHECK(test_transition_eviction_inline_once() == 0);
    CHECK(test_css_transition_lifecycle() == 0);
    CHECK(test_transition_snapshot_refusal_releases_arrays() == 0);
    CHECK(test_transition_timer_exhaustion() == 0);
    CHECK(test_transition_first_change() == 0);
    CHECK(test_animation_lifecycle_clock() == 0);
    CHECK(test_transition_document_listener() == 0);
    CHECK(test_transition_handler_replacement() == 0);
    CHECK(test_transition_negative_delay() == 0);
    CHECK(test_transition_named_colors() == 0);
    CHECK(test_transition_style_read_baseline() == 0);
    CHECK(test_transition_watch_scopes() == 0);
    CHECK(test_transition_listener_discovery_reuse() == 0);
    CHECK(test_transition_discovery_uses_changed_subtree() == 0);
    CHECK(test_easing_validation_agreement() == 0);
    CHECK(test_animate_default_easing() == 0);
    CHECK(test_long_linear_easing() == 0);
    CHECK(test_animation_cascade() == 0);
    CHECK(test_animation_events() == 0);
    CHECK(test_animation_counts() == 0);
    CHECK(test_author_error_text_is_not_fatal() == 0);
    CHECK(test_emergency_break_uses_pair_kerning() == 0);
    CHECK(test_text_highlight_geometry() == 0);
    CHECK(test_managed_challenge_script_heap() == 0);
    CHECK(test_streamed_inline_script_refused_while_streaming() == 0);
    CHECK(test_streamed_inline_script_rewrites_itself() == 0);
    CHECK(test_parser_blocking_script_beside_stuck_loads() == 0);
    CHECK(test_deferred_image_relayout_requests_repaint() == 0);
    CHECK(test_deferred_image_retry_fires_load() == 0);
    CHECK(test_committed_document_glyph_script_hints() == 0);
    CHECK(test_responsive_navigation_convergence() == 0);
    CHECK(test_animated_canvas_follows_transactional_page_move() == 0);
    CHECK(test_embedder_canvas_2d_limits(false) == 0);
    CHECK(test_embedder_canvas_2d_limits(true) == 0);
    CHECK(test_scrollable_provisional_navigation() == 0);
    CHECK(test_reader_screen_masthead() == 0);
    CHECK(test_reader_screen_masthead_night() == 0);
    CHECK(test_reader_screen_masthead_share_lifetimes() == 0);
    CHECK(test_reader_screen_text_first() == 0);
    CHECK(test_provisional_preview_retries_and_refreshes(false, false) == 0);
    CHECK(test_provisional_preview_retries_and_refreshes(true, false) == 0);
    CHECK(test_provisional_preview_retries_and_refreshes(false, true) == 0);
    CHECK(test_provisional_preview_empty_backoff() == 0);
    CHECK(test_large_static_page_commits_provisionally() == 0);
    CHECK(test_streamed_article_keeps_input_on_layout_pressure() == 0);
    CHECK(test_scroll_noop_reports_unchanged() == 0);
    CHECK(test_bounded_focus_frontend_settles() == 0);
    CHECK(test_bounded_focus_pending_mutations_settle() == 0);
    CHECK(test_preview_scrolls_ahead_during_load(false) == 0);
    CHECK(test_preview_scrolls_ahead_during_load(true) == 0);
    CHECK(test_preview_rests_between_extensions() == 0);
    CHECK(test_preview_rest_waits_for_style_preparation() == 0);
    CHECK(test_preview_focus_and_activation() == 0);
    CHECK(test_preview_scroll_precedes_autofocus() == 0);
    CHECK(test_preview_author_replaces_field() == 0);
    CHECK(test_preview_waits_out_style_run() == 0);
    CHECK(test_youtube_localized_watch_metadata() == 0);
    CHECK(test_youtube_lite_escaped_title_is_valid_utf8() == 0);
    CHECK(test_youtube_cooperative_build_convergence() == 0);
    CHECK(test_youtube_provider_costs() == 0);
    CHECK(test_youtube_repeated_journey_ownership() == 0);
    CHECK(test_youtube_initial_tiles_are_coalesced() == 0);
    CHECK(test_youtube_home_topics_are_lazy() == 0);
    CHECK(test_settings_failure_policy_with_engine() == 0);
    CHECK(test_settings_boot_and_refresh_with_engine() == 0);
    CHECK(test_youtube_personalized_home() == 0);
    CHECK(test_youtube_channel_picker() == 0);
    CHECK(test_youtube_resume_metadata() == 0);
    CHECK(test_youtube_recent_history() == 0);
    CHECK(test_youtube_rating_status_confirmation() == 0);
    CHECK(test_youtube_library_actions() == 0);
    CHECK(test_youtube_library_native_action() == 0);
    CHECK(test_youtube_superseded_search_journey() == 0);
    CHECK(test_youtube_interrupted_details() == 0);
    CHECK(test_youtube_results_player_handoff() == 0);
    CHECK(test_youtube_interrupted_playlist() == 0);
    CHECK(test_youtube_suggestion_queue() == 0);
    CHECK(test_youtube_history_reordered_results() == 0);
    CHECK(test_youtube_history_keeps_duplicate_playlist_occurrence() == 0);
    CHECK(test_youtube_refresh_does_not_own_a_later_search_edit() == 0);
    CHECK(test_youtube_refresh_defers_to_later_browsing() == 0);
    CHECK(test_youtube_header_refresh_keeps_recommendation_focus() == 0);
    CHECK(test_youtube_signout_retires_ready_recommendations() == 0);
    CHECK(test_youtube_provider_layout_states() == 0);
    CHECK(test_youtube_system_language() == 0);
    CHECK(test_youtube_filters_and_chapters() == 0);
    CHECK(test_youtube_watch_timestamps() == 0);
    CHECK(test_youtube_watch_next_cards() == 0);
    CHECK(test_youtube_watch_commit_defers_avatar() == 0);
    CHECK(test_youtube_history_page() == 0);
    CHECK(test_youtube_like_action() == 0);
    CHECK(test_youtube_like_canonical_link() == 0);
    CHECK(test_youtube_missing_initial_data_terminates() == 0);
    CHECK(test_google_search_compatibility_adapter() == 0);
    CHECK(test_google_search_identity() == 0);
    CHECK(test_google_accounts_identity() == 0);
    CHECK(test_accounts_password_redirect_chain() == 0);
    CHECK(test_long_redirect_hop_chain() == 0);
    CHECK(test_handoff_chain_facts() == 0);
    CHECK(test_worker_path_response_cookies() == 0);
    CHECK(test_reader_presentation_adapter() == 0);
    CHECK(test_reader_switch_reuses_page_stylesheet_responses(false) == 0);
    CHECK(test_reader_switch_reuses_page_stylesheet_responses(true) == 0);
    CHECK(test_blank_reader_frontend_recovery() == 0);
    CHECK(test_declared_media_card_recovery() == 0);
    CHECK(test_focus_page_media() == 0);
    CHECK(test_basic_view_admission_and_presentation() == 0);
    CHECK(test_basic_view_recovery_memory_limited_with_navigation() == 0);
    CHECK(test_image_button_submits_place() == 0);
    CHECK(test_basic_view_recovery_live_realm_oom() == 0);
    CHECK(test_basic_view_recovery_compile_refusal() == 0);
    CHECK(test_basic_view_recovery_large_and_hidden_pages() == 0);
    CHECK(test_basic_view_reclaims_script_heap() == 0);
    CHECK(test_basic_view_publishes_exact_first_band() == 0);
    CHECK(test_basic_history_publishes_exact_band() == 0);
    CHECK(test_basic_view_focus_reads_visible_controls_in_order() == 0);
    CHECK(test_basic_view_skip_to_retained_main() == 0);
    CHECK(test_basic_view_shows_only_working_labelled_actions() == 0);
    CHECK(test_basic_view_matches_nearest_nonfixed_reading_anchor() == 0);
    CHECK(test_basic_view_restores_only_matching_focus() == 0);
    CHECK(test_basic_view_keeps_both_positions() == 0);
    CHECK(test_basic_view_native_root_provenance() == 0);
    CHECK(test_basic_view_handle_capacity_is_transactional() == 0);
    CHECK(test_basic_view_bypasses_author_delegated_actions() == 0);
    /* Native extracted-view provenance and form-safety boundaries. */
    CHECK(test_basic_view_form_safety_edges() == 0);
    CHECK(test_basic_view_multiple_select_refuses_transactionally() == 0);
    CHECK(test_reader_activation_freezes_exact_native_root() == 0);
    CHECK(test_reader_activation_retires_frame_without_main_runtime() == 0);
    CHECK(test_reader_manual_image_aliases() == 0);
    CHECK(test_reader_alias_relocation_rebinds_declined_auto_layout() == 0);
    CHECK(test_reader_deferred_images_alias_before_relayout() == 0);
    CHECK(test_cooperative_site_adapter_navigation() == 0);
    CHECK(test_fixed_image_publication() == 0);
    CHECK(test_headless_repeated_teardown() == 0);
    CHECK(test_single_active_engine() == 0);
    CHECK(test_late_candidate_failure_transaction() == 0);
    CHECK(test_allocator_owner_conflict_does_not_poison_engine() == 0);
    CHECK(test_incumbent_teardown_cannot_run_author_javascript() == 0);

    BrowserConfig font_profile;
    browser_config_init(&font_profile, NULL);
    CHECK(browser_config_apply_psp_memory_profile(&font_profile, BROWSER_PSP_MEMORY_REALISTIC)
          && font_profile.resources.maximum_font_bytes == 256u * 1024u
          && font_profile.resources.maximum_font_file_bytes == 256u * 1024u
          && font_profile.resources.maximum_font_face_backend_bytes == 256u * 1024u);
    CHECK(browser_config_apply_psp_memory_profile(&font_profile, BROWSER_PSP_MEMORY_STRICT)
          && font_profile.resources.maximum_font_file_bytes == 128u * 1024u
          && font_profile.resources.maximum_font_bytes == 256u * 1024u
          && font_profile.resources.maximum_font_face_backend_bytes == 256u * 1024u);

    BrowserConfig policy_config;
    browser_config_init(&policy_config, NULL);
    policy_config.memory_limit = 32u * MIB;
    policy_config.javascript.enabled = true;
    policy_config.javascript.document_scripts_enabled = true;
    char policy_error[128] = {0};
    BrowserEngine *policy_engine = browser_engine_create(
        &policy_config, policy_error, sizeof(policy_error));
    CHECK(policy_engine != NULL
          && browser_engine_set_javascript_enabled(policy_engine, false)
          && !browser_engine_config(policy_engine)->javascript.enabled
          && !browser_engine_config(policy_engine)
                  ->javascript.document_scripts_enabled
          && browser_engine_set_javascript_enabled(policy_engine, true)
          && browser_engine_config(policy_engine)->javascript.enabled
          && browser_engine_config(policy_engine)
                  ->javascript.document_scripts_enabled);
    /* Invalidating retained pixels shows nothing by itself: a pack that goes
       live has to tell the frontend to render the page again, once. */
    CHECK(!browser_engine_take_optional_glyph_repaint(policy_engine));
    CHECK(browser_engine_optional_glyphs_updated(policy_engine)
          && browser_engine_take_optional_glyph_repaint(policy_engine)
          && !browser_engine_take_optional_glyph_repaint(policy_engine));
    CHECK(browser_engine_optional_glyph_payloads_ready(policy_engine)
          && browser_engine_take_optional_glyph_repaint(policy_engine)
          && !browser_engine_take_optional_glyph_repaint(policy_engine));
    browser_engine_destroy(policy_engine);

    BrowserConfig invalid;
    browser_config_init(&invalid, NULL);
    invalid.history_capacity = 0;
    char error[128] = {0};
    CHECK(!browser_config_validate(&invalid, error, sizeof(error))
          && error[0] != '\0'
          && browser_engine_create(&invalid, error, sizeof(error)) == NULL);
    browser_config_init(&invalid, NULL);
    memset(invalid.device.name, 'x', sizeof(invalid.device.name));
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    invalid.memory_limit = SIZE_MAX;
    invalid.non_page_memory_reserve = 1;
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    invalid.non_page_memory_reserve =
        BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE - 1u;
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    invalid.declared_css_width = 480;
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    invalid.declared_css_width = 480;
    invalid.declared_css_height = 4097;
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    invalid.fonts.enabled = true;
    invalid.fonts.maximum_total_bytes = 1024;
    CHECK(!browser_config_validate(&invalid, error, sizeof(error)));
    browser_config_init(&invalid, NULL);
    CHECK(!browser_config_set_font_paths(
              &invalid, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 1024));
    CHECK(strcmp(tilefinch_diagnostic_severity_name(
                     (TilefinchDiagnosticSeverity) -1), "unknown") == 0
          && strcmp(tilefinch_diagnostic_subsystem_name(
                        (TilefinchDiagnosticSubsystem) -1), "unknown") == 0
          && strcmp(tilefinch_diagnostic_code_name(
                        (TilefinchDiagnosticCode) -1), "unknown") == 0);
    CHECK(tilefinch_error_is_certificate_verification_failure(
              "YouTube page fetch failed: mbedTLS: The certificate is not "
              "correctly signed by the trusted CA")
          && tilefinch_error_is_certificate_verification_failure(
              "SSL peer certificate verification failed")
          && tilefinch_error_is_certificate_verification_failure(
              "SSL certificate problem: unable to get local issuer "
              "certificate")
          && tilefinch_error_is_certificate_verification_failure(
              "TLS certificate is not correctly signed")
          && tilefinch_error_is_certificate_verification_failure(
              "X.509 certificate is not yet valid")
          && tilefinch_error_is_certificate_verification_failure(
              "The certificate validity starts in the future")
          && !tilefinch_error_is_certificate_verification_failure(
              "page mentions a certificate")
          && !tilefinch_error_is_certificate_verification_failure(
              "request deadline expired"));
    PspTimeFields rtc = {
        .year = 1970, .month = 1, .day = 1
    };
    time_t rtc_epoch = (time_t) -1;
    CHECK(psp_time_classify_utc(NULL, &rtc_epoch) == PSP_TIME_UNREADABLE
          && rtc_epoch == 0);
    rtc.year = 1969;
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch)
              == PSP_TIME_OUT_OF_TIME_T_RANGE
          && rtc_epoch == 0);
    rtc.year = 1970;
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch) == PSP_TIME_OK
          && rtc_epoch == 0);
    rtc = (PspTimeFields) {
        .year = 2037, .month = 12, .day = 31,
        .hour = 23, .minute = 59, .second = 59
    };
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch) == PSP_TIME_OK
          && (uint64_t) rtc_epoch == UINT64_C(2145916799));
    rtc.year = 2038;
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch)
              == PSP_TIME_OUT_OF_TIME_T_RANGE);
    rtc.year = 2040;
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch)
              == PSP_TIME_OUT_OF_TIME_T_RANGE);
    rtc = (PspTimeFields) {.year = 2028, .month = 2, .day = 30};
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch)
              == PSP_TIME_INVALID_FIELDS);
    rtc = (PspTimeFields) {
        .year = 2028, .month = 2, .day = 29, .microsecond = 1000000
    };
    CHECK(psp_time_classify_utc(&rtc, &rtc_epoch)
              == PSP_TIME_INVALID_FIELDS
          && strcmp(psp_time_status_name(PSP_TIME_UNREADABLE),
                    "unreadable") == 0);

    CHECK(tilefinch_tls_verification_guidance(
              0, false, PSP_TIME_UNREADABLE)
              == TILEFINCH_TLS_GUIDANCE_TIME
          && tilefinch_tls_verification_guidance(
                 0, false, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_DETAILS
          && tilefinch_tls_verification_guidance(
                 0, true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_DETAILS
          && tilefinch_tls_verification_guidance(
                 TILEFINCH_TLS_VERIFY_EXPIRED, true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_TIME
          && tilefinch_tls_verification_guidance(
                 TILEFINCH_TLS_VERIFY_FUTURE, true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_TIME
          && tilefinch_tls_verification_guidance(
                 TILEFINCH_TLS_VERIFY_HOSTNAME
                     | TILEFINCH_TLS_VERIFY_NOT_TRUSTED,
                 true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_REDIRECTED
          && tilefinch_tls_verification_guidance(
                 TILEFINCH_TLS_VERIFY_NOT_TRUSTED, true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_UNTRUSTED
          && tilefinch_tls_verification_guidance(
                 TILEFINCH_TLS_VERIFY_BAD_KEY, true, PSP_TIME_OK)
              == TILEFINCH_TLS_GUIDANCE_UNSUPPORTED);
    TilefinchTlsGuidance tls_guidance = TILEFINCH_TLS_GUIDANCE_NONE;
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "YouTube page fetch failed: mbedTLS error",
              TILEFINCH_TLS_VERIFY_FUTURE, true, PSP_TIME_OK,
              &tls_guidance), "Certificate not yet valid") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_TIME);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "The certificate validity starts in the future", 0, false,
              PSP_TIME_OK, &tls_guidance), "Certificate not yet valid") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_TIME);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "X.509 certificate is not yet valid", 0, true,
              PSP_TIME_OK, &tls_guidance), "Certificate not yet valid") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_TIME);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "certificate verification failed", 0, false,
              PSP_TIME_UNREADABLE, &tls_guidance), "PSP clock unavailable") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_TIME);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              NULL, 0, false, PSP_TIME_INVALID_FIELDS, NULL),
              "PSP clock unavailable") == 0);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              NULL, 0, false, PSP_TIME_OUT_OF_TIME_T_RANGE, &tls_guidance),
              "PSP clock unavailable") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_TIME);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "YouTube page fetch failed: request deadline expired", 0, false,
              PSP_TIME_OK, &tls_guidance), "YouTube page fetch failed") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_DETAILS);
    CHECK(strcmp(tilefinch_tls_verification_summary(
              "The certificate validity starts in the future",
              TILEFINCH_TLS_VERIFY_HOSTNAME, true, PSP_TIME_OK, &tls_guidance),
              "Secure page fetch failed") == 0
          && tls_guidance == TILEFINCH_TLS_GUIDANCE_REDIRECTED);
    puts("tilefinch-browser-engine-tests: all checks passed");
    return 0;
}
