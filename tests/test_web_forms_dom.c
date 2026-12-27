/* Forms, secondary documents and DOM-behaviour probes. Each probe is a
   JavaScript file in tests/fixtures/web-forms-dom/ that runs against a
   page body given here and sets globalThis.pocSummary to "OK" or to the
   list of failed expectations. Probes that cross a task boundary keep the
   runtime's owner loop turning until they report. */
#include "tilefinch/budget.h"
#include "tilefinch/controller.h"
#include "tilefinch/document.h"
#include "tilefinch/fetch.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/navigation.h"
#include "tilefinch/page_find.h"
#include "tilefinch/session.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MIB (1024u * 1024u)

static char *read_probe(const char *name)
{
    char path[1024];
    int written = snprintf(path, sizeof(path),
                           "%s/tests/fixtures/web-forms-dom/%s.js",
                           TILEFINCH_TEST_SOURCE_DIR, name);
    if (written < 0 || (size_t) written >= sizeof(path)) return NULL;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    char *source = NULL;
    if (fseek(file, 0, SEEK_END) == 0) {
        long end = ftell(file);
        if (end > 0 && end < 1024 * 1024 && fseek(file, 0, SEEK_SET) == 0) {
            source = malloc((size_t) end + 1u);
            if (source != NULL
                && fread(source, 1, (size_t) end, file) == (size_t) end) {
                source[end] = '\0';
            } else {
                free(source);
                source = NULL;
            }
        }
    }
    fclose(file);
    return source;
}

/* Runs probe `name` in a fresh realm whose document body is `body`. */
static int run_probe(const char *name, const char *body)
{
    printf("test: %s\n", name);
    char *probe = read_probe(name);
    if (probe == NULL) {
        fprintf(stderr, "%s: probe file missing\n", name);
        return 1;
    }
    static char page[64 * 1024];
    int written = snprintf(page, sizeof(page),
                           "<!doctype html><html><head><title>probe</title>"
                           "</head><body>%s</body></html>", body);
    if (written < 0 || (size_t) written >= sizeof(page)) {
        free(probe);
        return 1;
    }
    Budget budget;
    budget_init(&budget, 24u * MIB);
    if (!budget_install_lexbor(&budget)) {
        free(probe);
        return 1;
    }
    PocDocument document;
    if (!document_parse(&document, &budget, page, strlen(page), 17)) {
        free(probe);
        return 1;
    }
    BrowserSession session;
    if (!browser_session_init(&session, &budget, 64u * 1024u)) {
        document_destroy(&document);
        free(probe);
        return 1;
    }
    ScriptResult result = {0};
    ScriptRuntime *runtime = script_runtime_create_deferred(
        &document, &budget, 12u * MIB, 3000,
        "https://forms.test/probe", &session, &result);
    bool ran = runtime != NULL
        && script_runtime_evaluate_diagnostic(runtime, probe, name, &result);
    for (unsigned turn = 0; ran && turn < 32u
         && strcmp(result.summary, "OK") != 0
         && strncmp(result.summary, "FAIL", 4) != 0; turn++)
        ran = script_runtime_advance(runtime, 16u, 16u, &result);
    bool ok = ran && result.success && strcmp(result.summary, "OK") == 0;
    if (!ok)
        fprintf(stderr, "%s: ran=%d success=%d summary=%s error=%s\n", name,
                ran, result.success, result.summary, result.error);
    if (runtime != NULL) script_runtime_destroy(runtime);
    document_destroy(&document);
    browser_session_destroy(&session);
    free(probe);
    if (budget.current != 0) {
        fprintf(stderr, "%s: %zu bytes left owned\n", name, budget.current);
        ok = false;
    }
    if (!budget_uninstall_lexbor(&budget)) ok = false;
    return ok ? 0 : 1;
}

/* Runs probe `name` on a committed, laid-out 480 px page whose body is
   `body`: for geometry, which the bare realm above does not have. */
static int run_layout_probe(const char *name, const char *body)
{
    printf("test: %s\n", name);
    char *probe = read_probe(name);
    if (probe == NULL) {
        fprintf(stderr, "%s: probe file missing\n", name);
        return 1;
    }
    static char page[64 * 1024];
    int written = snprintf(page, sizeof(page),
                           "<!doctype html><html><head><title>probe</title>"
                           "<meta name=viewport content='width=device-width'>"
                           "</head><body>%s</body></html>", body);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    if (written < 0 || (size_t) written >= sizeof(page)
        || !budget_install_lexbor(&budget)) {
        free(probe);
        return 1;
    }
    static NavigationSession session;
    bool ok = navigation_init(&session, &budget, 2);
    if (ok) {
        navigation_enable_scripts(&session, 8u * MIB, 1000);
        ok = navigation_commit_html(&session, navigation_begin(&session),
                                    "https://forms.test/layout", page,
                                    (size_t) written, 480, NULL, NULL, true)
            && script_runtime_evaluate_diagnostic(
                   session.page.runtime, probe, name,
                   &session.page.script_result)
            && strcmp(session.page.script_result.summary, "OK") == 0;
        if (!ok)
            fprintf(stderr, "%s: summary=%s error=%s load=%s\n", name,
                    session.page.script_result.summary,
                    session.page.script_result.error, session.last_error);
        navigation_destroy(&session);
    }
    free(probe);
    if (budget.current != 0) {
        fprintf(stderr, "%s: %zu bytes left owned\n", name, budget.current);
        ok = false;
    }
    if (!budget_uninstall_lexbor(&budget)) ok = false;
    return ok ? 0 : 1;
}

/* Writes a one-response replay fixture for `url` serving `body` as HTML
   into a new temporary directory, so a probe page is fed through the
   streaming parser (its scripts run parser-blocking, as on a real load). */
static bool write_page_fixture(char directory[128], const char *url,
                               const char *body)
{
    snprintf(directory, 128, "%s", "/tmp/tilefinch-forms-dom-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    size_t length = strlen(body);
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t at = 0; at < length; at++) {
        hash ^= (unsigned char) body[at];
        hash *= UINT64_C(1099511628211);
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL && fwrite(body, 1, length, file) == length;
    if (file != NULL) ok = fclose(file) == 0 && ok;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    file = ok ? fopen(path, "wb") : NULL;
    ok = file != NULL && fprintf(
        file,
        "psp-http-trace=10\ncookie-values=redacted\n"
        "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=1\n"
        "async-delay-pumps=0\nexternal-cancel=0\n"
        "transport-timeout=0\nredirect-origin-tainted=0\nerror=\n"
        "request-body-length=0\n"
        "request-body-hash=cbf29ce484222325\nrequest-content-type=\n"
        "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
        "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
        "request-allow-http-errors=1\nrequest-enforce-cors=0\n"
        "request-redirect-same-origin-only=0\n"
        "request-cors-cached-response-validated=0\n"
        "request-if-none-match=\nrequest-if-modified-since=\n"
        "request-referer=\nrequest-origin=\nrequest-accept=\n"
        "request-sec-fetch-dest=\nrequest-sec-fetch-mode=\n"
        "request-sec-fetch-site=\nrequest-send-client-hints=0\n"
        "request-client-hint-tokens=\nrequest-client-hint-origin=\n"
        "request-send-low-client-hints=1\nrequest-sec-fetch-user=0\n"
        "request-upgrade-insecure=0\nrequest-user-agent=\n"
        "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
        "request-credential-origin=\nrequest-initiator-url=\n"
        "request-referrer-source=\nrequest-referrer-policy=\n"
        "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
        "effective-url=%s\ncontent-type=text/html\netag=\n"
        "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
        "server=fixture\ncf-ray=\n"
        "response-referrer-policy-metadata-valid=1\n"
        "response-referrer-policy-present=0\n"
        "response-referrer-policy=\n"
        "response-security-headers-truncated=0\n"
        "response-header-count=1\nset-cookie-count=0\n"
        "response-header-0=content-type: text/html\n",
        url, url, length, (unsigned long long) hash, url) > 0;
    if (file != NULL) ok = fclose(file) == 0 && ok;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    file = ok ? fopen(path, "wb") : NULL;
    ok = file != NULL
        && fprintf(file, "psp-http-trace-clock=1\norigin-ms=1000\n") > 0;
    if (file != NULL) ok = fclose(file) == 0 && ok;
    return ok;
}

static void remove_page_fixture(const char *directory)
{
    static const char *const names[] = {"0000.body", "0000.meta", "trace.meta"};
    char path[192];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, names[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
}

/* Runs probe `name` after a streamed load of a page whose body is `body`:
   the page's own scripts run as the parser reaches them. */
static int run_stream_probe(const char *name, const char *body)
{
    printf("test: %s\n", name);
    char *probe = read_probe(name);
    if (probe == NULL) {
        fprintf(stderr, "%s: probe file missing\n", name);
        return 1;
    }
    static char page[64 * 1024];
    static const char url[] = "https://forms.test/stream";
    int written = snprintf(page, sizeof(page),
                           "<!doctype html><html><head><title>probe</title>"
                           "</head><body>%s</body></html>", body);
    char directory[128] = {0};
    bool fixture = written > 0 && (size_t) written < sizeof(page)
        && write_page_fixture(directory, url, page);
    Budget budget;
    budget_init(&budget, 32u * MIB);
    bool lexbor = fixture && budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    static NavigationSession session;
    memset(&session, 0, sizeof(session));
    bool browser_ready = lexbor
        && browser_session_init(&browser, &budget, 64u * 1024u);
    bool ready = browser_ready && navigation_init(&session, &budget, 2);
    char error[256] = {0};
    if (ready) {
        navigation_attach_browser_session(&session, &browser);
        navigation_enable_scripts(&session, 8u * MIB, 1000);
        navigation_enable_document_scripts(
            &session, 8, 64u * 1024u, 64u * 1024u, 1000);
    }
    bool replaying = ready && fetch_trace_replay_begin_response_keyed(
        directory, error, sizeof(error));
    bool loaded = replaying && navigation_load_url(
        &session, navigation_begin(&session), url, 64u * 1024u, 1000, 480,
        NULL, NULL, true);
    bool ok = loaded && session.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               session.page.runtime, probe, name,
               &session.page.script_result)
        && strcmp(session.page.script_result.summary, "OK") == 0;
    if (!ok)
        fprintf(stderr, "%s: loaded=%d summary=%s error=%s load=%s "
                "replay=%s\n", name, loaded,
                session.page.script_result.summary,
                session.page.script_result.error, session.last_error, error);
    if (replaying) fetch_trace_end();
    if (ready) navigation_destroy(&session);
    if (browser_ready) browser_session_destroy(&browser);
    free(probe);
    if (lexbor && budget.current != 0) {
        fprintf(stderr, "%s: %zu bytes left owned\n", name, budget.current);
        ok = false;
    }
    if (lexbor && !budget_uninstall_lexbor(&budget)) ok = false;
    if (fixture) remove_page_fixture(directory);
    return ok ? 0 : 1;
}

/* What the page's scripts logged, after the pending tasks ran. */
static bool reader_logged(NavigationSession *session, const char *wanted)
{
    bool ran = navigation_advance_runtime(session, 40u, 32u)
        && script_runtime_evaluate_diagnostic(
               session->page.runtime,
               "globalThis.pocSummary=log.join(' ');log.length=0", "log",
               &session->page.script_result);
    const char *logged = session->page.script_result.summary;
    if (ran && strcmp(logged, wanted) == 0) return true;
    fprintf(stderr, "reader: wanted [%s], logged [%s] %s\n", wanted, logged,
            session->page.script_result.error);
    return false;
}

/* A press and release at a point; whether the page logged WANTED and, with
   ADDRESS, whether the press followed a link that ends in it. */
static bool reader_press(BrowserController *controller, int x, int y,
                         const char *wanted, const char *address)
{
    bool activate = false;
    ControllerAction action = {0};
    if (controller_pointer_event(controller, CONTROLLER_POINTER_DOWN, x, y,
                                 &activate)
        && controller_pointer_event(controller, CONTROLLER_POINTER_UP, x, y,
                                    &activate)
        && activate) (void) controller_activate(controller, &action);
    size_t length = strlen(action.url);
    size_t tail = address == NULL ? 0 : strlen(address);
    if (address == NULL ? action.type == CONTROLLER_ACTION_NAVIGATE
        : action.type != CONTROLLER_ACTION_NAVIGATE || length < tail
            || strcmp(action.url + length - tail, address) != 0) {
        fprintf(stderr, "press at %d,%d: action %d %s\n", x, y,
                (int) action.type, action.url);
        return false;
    }
    return reader_logged(controller->navigation, wanted);
}

/* The reader's side: presses on the parts of a picture, inert content, the
   engine's own details label, the tab order and edits at the caret. */
static int run_reader(void)
{
    puts("test: presses, tab order and edits");
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}body>*{position:absolute;margin:0;top:0;left:0}"
        "</style><img id=im usemap=#m width=100 height=60 src='data:image/gif;"
        "base64,R0lGODlhAQABAIAAAP8AAP///yH5BAAAAAAALAAAAAABAAEAAAICRAEAOw=='>"
        "<map name=m><area id=box coords='0,0,30,30' href=#box>"
        "<area id=round shape=circle coords='60,30,20' href=#round>"
        "<area id=edge shape=poly coords='0,40 20,40 0,60' href=#edge></map>"
        "<svg id=pic style='left:120px' width=60 height=60 viewBox='0 0 60 60'>"
        "<a href=#pic><path id=tri d='M0 0L60 0L0 60Z'/></a>"
        "<circle id=ring cx=45 cy=45 r=8 fill=none stroke=red stroke-width=2 />"
        "</svg><div id=off inert style='left:200px'>"
        "<button id=dead style='width:60px;height:30px'>deadword</button></div>"
        "<details id=det style='left:300px;width:100px'><p>inner</p></details>"
        "<details id=shut style='top:200px'><summary>s</summary>"
        "<p id=deep>deep</p></details>"
        "<div style='top:100px'><input id=late tabindex=3><input id=first "
        "tabindex=1><input id=field><input id=r1 type=radio name=r>"
        "<input id=r2 type=radio name=r checked><input id=never tabindex=-1>"
        "</div><script>const log=[];for(const type of ['click','toggle',"
        "'change'])addEventListener(type,e=>log.push(type+':'+(e.target.id||"
        "e.target.localName)),true);</script>";
    Budget budget;
    budget_init(&budget, 32u * MIB);
    if (!budget_install_lexbor(&budget)) return 1;
    static NavigationSession session;
    memset(&session, 0, sizeof(session));
    static BrowserController controller;
    bool ready = navigation_init(&session, &budget, 2);
    navigation_enable_scripts(&session, 8u * MIB, 1000);
    ready = ready && navigation_commit_html(
        &session, navigation_begin(&session), "https://forms.test/reader",
        page, sizeof(page) - 1u, 480, NULL, NULL, true)
        && controller_init(&controller, &session);
    bool ok = ready
        && reader_press(&controller, 10, 10, "click:box", "#box")
        && reader_press(&controller, 60, 45, "click:round", "#round")
        && reader_press(&controller, 5, 50, "click:edge", "#edge")
        && reader_press(&controller, 18, 58, "click:im", NULL)
        && reader_press(&controller, 125, 5, "click:tri", "#pic")
        && reader_press(&controller, 165, 37, "click:ring", NULL)
        && reader_press(&controller, 165, 45, "click:pic", NULL)
        && reader_press(&controller, 310, 6, "click:det toggle:det", NULL);
    /* Inert content is under no press, focus or find. */
    ok = ok && reader_press(&controller, 210, 10, "click:html", NULL);
    PageFindIndex find = {0};
    ok = ok && page_find_build(&find, &budget, &session.page.layout, "deadword")
        && find.match_count == 0;
    page_find_clear(&find);
    ok = ok && page_find_build(&find, &budget, &session.page.layout, "inner")
        && find.match_count == 1;
    page_find_clear(&find);
    /* A fragment inside closed details opens it. */
    ok = ok && script_runtime_evaluate_diagnostic(
                   session.page.runtime, "location.hash='deep'", "fragment",
                   &session.page.script_result)
        && reader_logged(&session, "toggle:shut");

    char order[512] = "";
    ok = ok && controller_init(&controller, &session);
    for (unsigned i = 0; ok && i < 24u && controller_focus_next(&controller);
         i++) {
        const char *id = controller.focus_node == NULL ? NULL
            : document_attribute(controller.focus_node, "id", NULL);
        size_t used = strlen(order);
        snprintf(order + used, sizeof(order) - used, "%s ", id ? id : "-");
    }
    if (strncmp(order, "first late box round edge ", 26) != 0
        || strstr(order, "r2 ") == NULL || strstr(order, "r1 ") != NULL
        || strstr(order, "dead") != NULL || strstr(order, "never") != NULL) {
        fprintf(stderr, "tab order: %s\n", order);
        ok = false;
    }

#ifdef TILEFINCH_HOST_VIEWS
    lxb_dom_node_t *field = NULL;
    for (size_t i = 0; i < session.page.layout.control_count; i++) {
        lxb_dom_node_t *node = session.page.layout.controls[i].node;
        const char *id = document_attribute(node, "id", NULL);
        if (id != NULL && strcmp(id, "field") == 0) field = node;
    }
    char value[32] = "";
    ok = ok && controller_focus_node(&controller, field)
        && controller_insert_text(&controller, "ad", 2)
        && controller_move_caret(&controller, CONTROLLER_CARET_LEFT, false)
        && controller_insert_text(&controller, "bxc", 3)
        && controller_move_caret(&controller, CONTROLLER_CARET_LEFT, false)
        && controller_backspace(&controller)
        && controller_text_value(&controller, value, sizeof(value), NULL)
        && strcmp(value, "abcd") == 0
        && controller_move_caret(&controller, CONTROLLER_CARET_ALL, false)
        && controller_insert_text(&controller, "z", 1)
        && controller_text_value(&controller, value, sizeof(value), NULL)
        && strcmp(value, "z") == 0
        && reader_logged(&session, "")
        && controller_focus_next(&controller)
        && reader_logged(&session, "change:field");
    if (!ok) fprintf(stderr, "edited to %s\n", value);
#endif
    navigation_destroy(&session);
    if (budget.current != 0) {
        fprintf(stderr, "reader: %zu bytes left owned\n", budget.current);
        ok = false;
    }
    if (!budget_uninstall_lexbor(&budget)) ok = false;
    return ok ? 0 : 1;
}

/* A page without scripts: the engine's defaults do the same. */
static int run_scriptless_reader(void)
{
    puts("test: presses without scripts");
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}body>*{position:absolute;margin:0;top:0;left:0}"
        "</style><details id=det style='width:100px'><p>inner</p></details>"
        "<details id=sum style='left:120px;width:100px'><summary>s</summary>"
        "<p>inner</p></details><svg style='left:240px' width=60 height=60>"
        "<a href=#pic><path d='M0 0L60 0L0 60Z'/></a></svg>"
        "<form action=/find style='left:320px'><button name=q value=1 "
        "style='width:60px;height:30px'>go</button></form>";
    Budget budget;
    budget_init(&budget, 16u * MIB);
    if (!budget_install_lexbor(&budget)) return 1;
    static NavigationSession session;
    memset(&session, 0, sizeof(session));
    static BrowserController controller;
    bool ok = navigation_init(&session, &budget, 2)
        && navigation_commit_html(
               &session, navigation_begin(&session),
               "https://forms.test/plain", page, sizeof(page) - 1u, 480,
               NULL, NULL, true)
        && controller_init(&controller, &session);
    static const struct { int x; const char *id; } details[] = {
        {10, "det"}, {130, "sum"}};
    ControllerAction action = {0};
    for (size_t i = 0; ok && i < sizeof(details) / sizeof(details[0]); i++) {
        bool activate = false;
        ok = controller_pointer_event(&controller, CONTROLLER_POINTER_DOWN,
                                      details[i].x, 6, &activate)
            && controller_pointer_event(&controller, CONTROLLER_POINTER_UP,
                                        details[i].x, 6, &activate)
            && activate && controller_activate(&controller, &action);
        const char *open = NULL;
        for (size_t box = 0; box < session.page.layout.node_box_count; box++) {
            lxb_dom_node_t *node = session.page.layout.node_boxes[box].node;
            const char *id = document_attribute(node, "id", NULL);
            if (id != NULL && strcmp(id, details[i].id) == 0)
                open = document_attribute(node, "open", NULL);
        }
        if (open == NULL) {
            fprintf(stderr, "%s stayed closed\n", details[i].id);
            ok = false;
        }
    }
    bool activate = false;
    ok = ok && controller_pointer_event(&controller, CONTROLLER_POINTER_DOWN,
                                        245, 5, &activate)
        && controller_pointer_event(&controller, CONTROLLER_POINTER_UP,
                                    245, 5, &activate)
        && activate && controller_activate(&controller, &action)
        && action.type == CONTROLLER_ACTION_NAVIGATE
        && strcmp(action.url, "https://forms.test/plain#pic") == 0;
    if (!ok) fprintf(stderr, "svg link: %d %s\n", (int) action.type, action.url);
    /* A GET describes no body. */
    ok = ok && controller_focus_at(&controller, 330, 10)
        && controller_activate(&controller, &action)
        && action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strcmp(action.method, "GET") == 0 && action.content_type[0] == '\0'
        && strcmp(action.url, "https://forms.test/find?q=1") == 0;
    if (!ok) fprintf(stderr, "form: %d %s\n", (int) action.type, action.url);
    navigation_destroy(&session);
    if (budget.current != 0) ok = false;
    if (!budget_uninstall_lexbor(&budget)) ok = false;
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    static const struct {
        const char *name;
        const char *body;
    } probes[] = {
        {"custom-element-connection", "<div id=host></div>"},
        {"custom-element-define", "<div id=host></div>"},
        {"control-state-capacity", "<div id=host></div>"},
        {"secondary-documents", "<div id=host></div>"},
        {"document-names", "<div id=host></div>"},
        {"page-document-children", "<div id=host></div>"},
        {"dom0-forms", "<div id=host></div>"},
        {"control-defaults", "<div id=host></div>"},
        {"control-values", "<div id=host></div>"},
        {"dialog-submission", "<div id=host></div>"},
        {"focus-rendering", "<div id=host></div>"},
        {"range-text", "<div id=host></div>"},
        {"engine-markers", "<div id=host></div>"},
        {"offset-rounding", "<div id=host></div>"},
        {"dom-gaps", "<div id=host><p id=para>a<b>b</b>c</p></div>"},
    };
    static const struct {
        const char *name;
        const char *body;
    } layout_probes[] = {
        {"computed-gradients", "<div id=host></div>"},
        {"nested-column-flex",
         "<style>"
         ".outer{display:flex;flex-direction:column;width:300px;height:200px;row-gap:5px;line-height:20px}"
         ".grow{display:flex;flex-direction:column;flex:1 1 0;min-height:0}"
         ".inner{height:100%;flex:none;min-height:0}"
         ".tail>div{height:40px}"
         ".generated::after{content:'END';display:block;height:12px;flex:none;min-height:0}"
         "</style>"
         "<div class=outer id=outer><section class=grow id=grow>"
         "<a class=inner id=inner href=/inside>Inside</a></section>"
         "<footer class=tail id=tail><div><a href=/after>After</a></div></footer>"
         "</div><div class='outer generated' id=extra><section class=grow id=extraGrow>"
         "<a class=inner id=extraInner href=/inside>Inside</a></section>"
         "<footer class=tail id=extraTail><div><a href=/after>After</a></div></footer>Tail</div>"},
        {"offset-geometry",
         "<style>body{margin:8px}div{margin:0}</style>"
         "<div style='height:600px'></div><div id=target>t</div>"
         "<div id=fixed style='position:fixed;top:20px;left:0'>f</div>"
         "<div id=odd style='width:100.6px;height:49.6px'></div>"
         "<div style='height:2000px'></div>"},
    };
    static const struct {
        const char *name;
        const char *body;
    } stream_probes[] = {
        {"source-url", "<base href='/assets/'><div id=host></div>"
         "<script src='data:text/javascript,globalThis.scriptSource%3D"
         "document.currentScript.src'></script>"},
        /* Elements the parser adds after their definition are upgraded no
           later than the next definition of any name. */
        {"parsed-after-define",
         "<div id=host></div><script>globalThis.seen=[];"
         "customElements.define('y-a',class extends HTMLElement{"
         "connectedCallback(){seen.push(this.id)}})</script>"
         "<y-a id=a1></y-a><section><y-a id=a2></y-a></section>"
         "<script>customElements.define('y-z',class extends HTMLElement{});"
         "globalThis.afterDefine=seen.join()</script><y-a id=a3></y-a>"},
        {"removed-body",
         "<div id=a>before</div><script>globalThis.removedBody = document.body;"
         "document.body.remove();globalThis.afterRemove = String(document.body)"
         "</script><p id=after>after</p><script>globalThis.late = 1</script>"},
    };
    int failures = 0;
    for (size_t at = 0; at < sizeof(probes) / sizeof(probes[0]); at++) {
        if (argc == 2 && strcmp(argv[1], probes[at].name) != 0) continue;
        failures += run_probe(probes[at].name, probes[at].body);
    }
    for (size_t at = 0; at < sizeof(layout_probes) / sizeof(layout_probes[0]);
         at++) {
        if (argc == 2 && strcmp(argv[1], layout_probes[at].name) != 0)
            continue;
        failures += run_layout_probe(layout_probes[at].name,
                                     layout_probes[at].body);
    }
    for (size_t at = 0; at < sizeof(stream_probes) / sizeof(stream_probes[0]);
         at++) {
        if (argc == 2 && strcmp(argv[1], stream_probes[at].name) != 0)
            continue;
        failures += run_stream_probe(stream_probes[at].name,
                                     stream_probes[at].body);
    }
    if (argc < 2 || strcmp(argv[1], "reader") == 0)
        failures += run_reader() + run_scriptless_reader();
    if (failures != 0) return 1;
    puts("web forms and DOM tests passed");
    return 0;
}
