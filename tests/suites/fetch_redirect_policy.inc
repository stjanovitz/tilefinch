static bool test_redirect_callback_abort_classification(void)
{
    CHECK(!tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_OK, true, true, false));
    CHECK(tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_WRITE_ERROR, true, true, false));
    CHECK(tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_HTTP2, true, true, false));
    CHECK(tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_ABORTED_BY_CALLBACK, true, true, false));
    CHECK(!tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_RECV_ERROR, false, true, false));
    CHECK(!tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_RECV_ERROR, true, false, false));
    CHECK(!tilefinch_fetch_redirect_callback_abort_expected(
              CURLE_RECV_ERROR, true, true, true));
    return true;
}

/* Fidelity symmetric exclusions: a host entry blocks that host and its
   subdomains; a host/path-prefix entry blocks only that route. */
static bool test_blocked_origin_routes(void)
{
    const char *entries[] = {
        "mdnplay.dev", "developer.mozilla.org/pong/"
    };
    fetch_set_blocked_origins(entries, 2);
    CHECK(fetch_origin_blocked("https://mdnplay.dev/x"));
    CHECK(fetch_origin_blocked("https://e4bb.mdnplay.dev/runner.html?a=1"));
    CHECK(!fetch_origin_blocked("https://notmdnplay.dev/"));
    CHECK(fetch_origin_blocked("https://developer.mozilla.org/pong/get"));
    CHECK(fetch_origin_blocked(
        "https://developer.mozilla.org:443/pong/click?x=1"));
    CHECK(!fetch_origin_blocked("https://developer.mozilla.org/pong"));
    CHECK(!fetch_origin_blocked(
        "https://developer.mozilla.org/en-US/docs/pong/get"));
    CHECK(!fetch_origin_blocked("https://developer.mozilla.org/static/a.js"));
    CHECK(!fetch_origin_blocked("https://example.org/pong/get"));
    /* A redirect hop's long address is matched whole, host and route. */
    static char long_blocked[7000];
    static const char *const long_prefixes[] = {
        "https://e4bb.mdnplay.dev/runner.html?token=",
        "https://developer.mozilla.org/pong/click?token=",
        "https://developer.mozilla.org/static/a.js?token="
    };
    for (size_t i = 0; i < 3u; i++) {
        size_t prefix = strlen(long_prefixes[i]);
        memcpy(long_blocked, long_prefixes[i], prefix);
        memset(long_blocked + prefix, 't', sizeof(long_blocked) - 1u - prefix);
        long_blocked[sizeof(long_blocked) - 1u] = '\0';
        CHECK(fetch_origin_blocked(long_blocked) == (i < 2u));
    }
    fetch_set_blocked_origins(NULL, 0);
    CHECK(!fetch_origin_blocked("https://mdnplay.dev/x"));
    CHECK(!fetch_origin_blocked("https://developer.mozilla.org/pong/get"));
    return true;
}

static bool test_private_network_admission(Budget *budget, unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/final", port);
    TilefinchRequestContext context = {
        .target_url = url,
        .initiator_url = "http://public.example/page",
        .top_level_url = "http://public.example/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    FetchRequest transport = {0};
    FetchPreparedPageRequest prepared;
    const FetchRequest *request = NULL;
    FetchResult result = {.budget = budget};

    /* PNA classifies carrier-grade NAT and benchmark networks as non-public.
       The resolved-peer hook must reject both native and mapped-IPv6 forms
       before attempting a connection. */
    static const char *const special_targets[] = {
        "http://100.64.0.1/",
        "http://198.18.0.1/",
        "http://[::ffff:100.64.0.1]/",
        "http://[::ffff:198.18.0.1]/"
    };
    for (size_t i = 0;
        i < sizeof(special_targets) / sizeof(special_targets[0]); i++) {
        context.target_url = special_targets[i];
        CHECK(fetch_prepare_page_request_context(
            &context, context.initiator_url, NULL, NULL, NULL, NULL,
            &transport, &prepared, NULL));
        request = fetch_prepared_page_request(&prepared);
        result = (FetchResult) {.budget = budget};
        CHECK(!fetch_redirect(
                  budget, special_targets[i], request, &result)
              && strstr(result.error, "private network") != NULL);
        fetch_result_destroy(&result);
    }
    context.target_url = url;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, NULL, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_redirect(budget, url, request, &result)
          && strstr(result.error, "private network") != NULL);
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = budget};
    bool scheduled_blocked = fetch_scheduled(
        budget, url, request, &result);
    if (scheduled_blocked || strstr(result.error, "private network") == NULL) {
        fprintf(stderr,
                "scheduled PNA diagnostic: success=%u status=%ld error=%s\n",
                scheduled_blocked ? 1u : 0u, result.status_code,
                result.error);
    }
    CHECK(!scheduled_blocked
          && strstr(result.error, "private network") != NULL);
    fetch_result_destroy(&result);

    /* An explicitly entered local top-level navigation is the narrow user
       escape hatch. The public-page case above remains protected even when
       its destination is a top-level-looking URL. */
    context.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    context.destination = TILEFINCH_DESTINATION_DOCUMENT;
    context.top_level_navigation = true;
    context.user_activated = true;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, NULL, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_redirect(budget, url, request, &result)
          && strstr(result.error, "private network") != NULL);
    fetch_result_destroy(&result);

    context.initiator_url = NULL;
    context.top_level_url = url;
    context.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    context.destination = TILEFINCH_DESTINATION_DOCUMENT;
    context.top_level_navigation = true;
    context.user_activated = true;
    CHECK(fetch_prepare_page_request_context(
        &context, NULL, NULL, NULL, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    bool entered_local = fetch_redirect(budget, url, request, &result);
    if (!entered_local || result.status_code != 200) {
        fprintf(stderr,
                "entered LAN navigation diagnostic: success=%u status=%ld error=%s\n",
                entered_local ? 1u : 0u, result.status_code, result.error);
    }
    CHECK(entered_local && result.status_code == 200);
    fetch_result_destroy(&result);

    /* Once loaded, a local page may continue using its own address space.
       This positive control traverses the same resolved-peer hook. */
    context.initiator_url = url;
    context.top_level_url = url;
    context.mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    context.destination = TILEFINCH_DESTINATION_IMAGE;
    context.top_level_navigation = false;
    context.user_activated = false;
    CHECK(fetch_prepare_page_request_context(
        &context, url, NULL, NULL, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_redirect(budget, url, request, &result)
          && result.status_code == 200);
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_scheduled(budget, url, request, &result)
          && result.status_code == 200);
    fetch_result_destroy(&result);

    /* The isolated sign-in context may reach only a private origin that the
       detector already admitted. A portal page cannot use top-level
       navigation as a generic public-to-LAN escape, and media remains off. */
    BrowserSession portal_session;
    CHECK(browser_session_init(&portal_session, budget, 64u * 1024u));
    CHECK(browser_session_captive_portal_begin(&portal_session, url));
    context.initiator_url = url;
    context.top_level_url = url;
    context.target_url = url;
    context.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    context.destination = TILEFINCH_DESTINATION_DOCUMENT;
    context.top_level_navigation = true;
    context.user_activated = true;
    CHECK(fetch_prepare_page_request_context(
        &context, url, NULL, &portal_session, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_redirect(budget, url, request, &result)
          && result.status_code == 200);
    fetch_result_destroy(&result);

    context.mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    context.destination = TILEFINCH_DESTINATION_MEDIA;
    context.top_level_navigation = false;
    context.user_activated = false;
    CHECK(fetch_prepare_page_request_context(
        &context, url, NULL, &portal_session, NULL, NULL,
        &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_redirect(budget, url, request, &result));
    fetch_result_destroy(&result);
    browser_session_captive_portal_end(&portal_session);

    CHECK(browser_session_captive_portal_begin(
        &portal_session, "http://portal.public.example/start"));
    context.initiator_url = "http://portal.public.example/start";
    context.top_level_url = context.initiator_url;
    context.target_url = url;
    context.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    context.destination = TILEFINCH_DESTINATION_DOCUMENT;
    context.top_level_navigation = true;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &portal_session,
        NULL, NULL, &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_redirect(budget, url, request, &result)
          && strstr(result.error, "private network") != NULL);
    fetch_result_destroy(&result);
    browser_session_destroy(&portal_session);
    return true;
}

/* Requests the loopback server has had for /lan-long. */
static unsigned lan_long_hits(Budget *budget, unsigned port)
{
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/lan-long-hits", port);
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    FetchResult result = {.budget = budget};
    unsigned hits = 9999u;
    if (fetch_redirect(budget, url, &request, &result)
        && result.data != NULL)
        (void) sscanf(result.data, "hits=%u", &hits);
    fetch_result_destroy(&result);
    return hits;
}

/* A navigation's redirect hop may be up to 8,191 bytes. The local-network
   rule reads such a hop's host from the whole address, as it does a short
   one's, on the browser-thread transport and on the scheduler. */
static bool test_long_hop_local_network(Budget *budget, unsigned port)
{
    char start[160];
    /* A public page's navigation, admitted to the loopback server as a
       captive portal, redirects through a 7,000-byte address on
       192.168.1.1: a second address on the user's network, which the
       portal's grant does not cover. The first hop is made and the long
       one refused before any connection: the browser-thread transport as
       a private-network request, the scheduler (whose hops no longer see
       the portal navigation's own session) as a target outside the
       portal. */
    char portal[96];
    snprintf(portal, sizeof(portal), "http://127.0.0.1:%u/", port);
    snprintf(start, sizeof(start),
             "http://127.0.0.1:%u/lan-long?to=lan&len=7000", port);
    BrowserSession session = {0};
    CHECK(browser_session_init(&session, budget, 64u * 1024u)
          && browser_session_captive_portal_begin(&session, portal));
    TilefinchRequestContext context = {
        .target_url = start,
        .initiator_url = "http://public.example/page",
        .top_level_url = "http://public.example/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
    FetchRequest transport = {.method = "GET"};
    FetchPreparedPageRequest prepared;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        &transport, &prepared, NULL));
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL);
    for (unsigned scheduled = 0; scheduled < 2u; scheduled++) {
        unsigned before = lan_long_hits(budget, port);
        FetchResult result = {.budget = budget};
        bool followed = scheduled == 0u
            ? fetch_redirect(budget, start, request, &result)
            : fetch_scheduled(budget, start, request, &result);
        bool refused = scheduled == 0u
            ? strstr(result.error, "private network") != NULL
            : result.chain.limit == FETCH_CHAIN_LIMIT_TARGET
                  && result.chain.failed_hop == 0u
                  && result.status_code == 302;
        unsigned after = lan_long_hits(budget, port);
        if (followed || !refused || after != before + 1u)
            fprintf(stderr, "long LAN hop from a public page (%s): "
                            "followed=%d error=%s redirects=%u limit=%u "
                            "status=%ld hits=%u->%u\n",
                    scheduled == 0u ? "transport" : "scheduler", followed,
                    result.error, (unsigned) result.chain.redirects,
                    (unsigned) result.chain.limit, result.status_code,
                    before, after);
        CHECK(!followed && refused && after == before + 1u);
        fetch_result_destroy(&result);
    }
    browser_session_destroy(&session);

    /* An address the user typed on their own network (no page behind it)
       may follow its redirects there. Each hop's address is classified
       again, and a 7,000-byte one on loopback is still local, so the hop is
       made and the chain lands. A short parse of that hop would call it
       public, and the private-network guard would refuse it. */
    snprintf(start, sizeof(start),
             "http://127.0.0.1:%u/lan-long?to=loop&len=7000", port);
    FetchRequest typed = {
        .method = "GET",
        .sec_fetch_dest = "document",
        .sec_fetch_mode = "navigate",
        .sec_fetch_user = true
    };
    for (unsigned scheduled = 0; scheduled < 2u; scheduled++) {
        FetchResult result = {.budget = budget};
        bool followed = scheduled == 0u
            ? fetch_redirect(budget, start, &typed, &result)
            : fetch_scheduled(budget, start, &typed, &result);
        bool landed = followed && result.status_code == 200
            && result.data != NULL
            && strstr(result.data, "query=lan-long=1;") != NULL;
        if (!landed)
            fprintf(stderr, "long loopback hop of a typed address (%s): "
                            "followed=%d status=%ld error=%s\n",
                    scheduled == 0u ? "transport" : "scheduler", followed,
                    result.status_code, result.error);
        CHECK(landed);
        /* The scheduler counts the chain (the browser-thread transport
           keeps no FetchChainFacts). */
        CHECK(scheduled == 0u || result.chain.redirects == 2u);
        fetch_result_destroy(&result);
    }
    return true;
}

static char numeric_host_seen_url[TILEFINCH_URL_SERIALIZED_LIMIT];

/* Records the URL the policy admitted and refuses it, so no connection is
   attempted to the public addresses below. */
static bool numeric_host_record_and_refuse(const char *url)
{
    snprintf(numeric_host_seen_url, sizeof(numeric_host_seen_url), "%s",
             url == NULL ? "" : url);
    return false;
}

/* NET-1: a host that is a number is an IPv4 address to inet_aton, the PSP
   resolver and curl, however it is spelled. The policy used to call every
   dotless host "local network", so http://134744072/ (8.8.8.8) skipped
   HTTPS-first and its page could reach the LAN. Such hosts are classified
   by the address they denote: public ones are upgraded and protected,
   private ones keep the LAN escape hatch. */
static bool test_numeric_hosts_classified_by_address(Budget *budget,
                                                     unsigned port)
{
    static const char *const public_hosts[] = {
        "134744072",          /* 8.8.8.8 as one decimal number */
        "0x08080808",         /* hexadecimal */
        "8.526344",           /* a.b */
        "8.8.2056",           /* a.b.c */
        "010.010.010.010",    /* octal parts */
        "0x8.0x8.0x8.0x8",
        "[2001:db8::1]"       /* a public IPv6 literal has no dot either */
    };
    static const char *const private_hosts[] = {
        "3232235777",         /* 192.168.1.1 */
        "0xc0a80101",
        "0x7f.1",             /* 127.0.0.1 */
        "10.1",               /* 10.0.0.1 */
        "224.0.0.251",        /* multicast (224/4): mDNS */
        "239.255.255.250",    /* multicast: SSDP, which routers answer */
        "240.0.0.1",          /* reserved (240/4) */
        "255.255.255.255"     /* limited broadcast */
    };
    char url[256];
    for (size_t i = 0;
         i < sizeof(public_hosts) / sizeof(public_hosts[0]); i++) {
        FetchRequest navigation = {
            .method = "GET",
            .sec_fetch_dest = "document",
            .sec_fetch_mode = "navigate",
            .redirect_url_validator = numeric_host_record_and_refuse
        };
        CHECK(fetch_request_validate(&navigation, NULL));
        snprintf(url, sizeof(url), "http://%s/", public_hosts[i]);
        numeric_host_seen_url[0] = '\0';
        FetchResult result = {.budget = budget};
        CHECK(!fetch_redirect(budget, url, &navigation, &result));
        fetch_result_destroy(&result);
        if (strncmp(numeric_host_seen_url, "https://", 8) != 0) {
            fprintf(stderr, "numeric host %s was not upgraded: %s\n",
                    public_hosts[i], numeric_host_seen_url);
            return false;
        }
    }
    /* Out of range, and a stray octal digit: no address, so no request. */
    static const char *const no_hosts[] = {
        "http://4294967296/", "http://08/"
    };
    for (size_t i = 0; i < sizeof(no_hosts) / sizeof(no_hosts[0]); i++) {
        FetchRequest navigation = {
            .method = "GET",
            .sec_fetch_dest = "document",
            .sec_fetch_mode = "navigate",
            .redirect_url_validator = numeric_host_record_and_refuse
        };
        numeric_host_seen_url[0] = '\0';
        FetchResult result = {.budget = budget};
        CHECK(!fetch_redirect(budget, no_hosts[i], &navigation, &result));
        fetch_result_destroy(&result);
        CHECK(numeric_host_seen_url[0] == '\0');
    }
    for (size_t i = 0;
         i < sizeof(private_hosts) / sizeof(private_hosts[0]); i++) {
        FetchRequest navigation = {
            .method = "GET",
            .sec_fetch_dest = "document",
            .sec_fetch_mode = "navigate",
            .redirect_url_validator = numeric_host_record_and_refuse
        };
        snprintf(url, sizeof(url), "http://%s/", private_hosts[i]);
        numeric_host_seen_url[0] = '\0';
        FetchResult result = {.budget = budget};
        CHECK(!fetch_redirect(budget, url, &navigation, &result));
        fetch_result_destroy(&result);
        CHECK(strncmp(numeric_host_seen_url, "http://", 7) == 0);
    }

    /* A page served from a public numeric host is a public page: its
       subresources may not reach the loopback fixture. */
    char target[256];
    snprintf(target, sizeof(target), "http://127.0.0.1:%u/final", port);
    static const char *const public_pages[] = {
        "http://134744072/page",
        "http://0x08080808/page",
        "http://8.8.2056/page",
        "http://[2001:db8::1]/page"
    };
    FetchRequest transport = {0};
    FetchPreparedPageRequest prepared;
    for (size_t i = 0;
         i < sizeof(public_pages) / sizeof(public_pages[0]); i++) {
        TilefinchRequestContext context = {
            .target_url = target,
            .initiator_url = public_pages[i],
            .top_level_url = public_pages[i],
            .method = "GET",
            .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .destination = TILEFINCH_DESTINATION_IMAGE
        };
        CHECK(fetch_prepare_page_request_context(
            &context, context.initiator_url, NULL, NULL, NULL, NULL,
            &transport, &prepared, NULL));
        FetchResult result = {.budget = budget};
        bool loaded = fetch_redirect(
            budget, target, fetch_prepared_page_request(&prepared), &result);
        if (loaded || strstr(result.error, "private network") == NULL) {
            fprintf(stderr,
                    "page %s reached the LAN: success=%u status=%ld "
                    "error=%s\n", public_pages[i], loaded ? 1u : 0u,
                    result.status_code, result.error);
            fetch_result_destroy(&result);
            return false;
        }
        fetch_result_destroy(&result);
    }

    /* Positive control: a loopback page spelled as one number is still a
       local page and may keep using its own address space. */
    char local_page[256];
    snprintf(local_page, sizeof(local_page),
             "http://2130706433:%u/page", port);
    TilefinchRequestContext context = {
        .target_url = target,
        .initiator_url = local_page,
        .top_level_url = local_page,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, NULL, NULL, NULL,
        &transport, &prepared, NULL));
    FetchResult result = {.budget = budget};
    CHECK(fetch_redirect(
              budget, target, fetch_prepared_page_request(&prepared), &result)
          && result.status_code == 200);
    fetch_result_destroy(&result);
    return true;
}

/* BrowserEngine installs the process-wide Lexbor allocator. Keep this
   integration exercise after the redirect suite's other document tests so
   engine teardown does not uninstall their shared test Budget's hooks. */
static bool test_script_form_private_network_admission(unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/final", port);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    char engine_error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, engine_error,
                                                 sizeof(engine_error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    char form_page[512];
    snprintf(form_page, sizeof(form_page),
             "<!doctype html><form id=f action='%s' method=get></form>", url);
    for (unsigned route = 0; route < 2; route++) {
        CHECK(browser_engine_commit_html(engine, "https://public.example/page",
            form_page, strlen(form_page), true));
        NavigationSession *navigation = browser_engine_navigation(engine);
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            route == 0 ? "document.getElementById('f').submit()"
                       : "document.getElementById('f').requestSubmit()",
            "<script-local-form>", &navigation->page.script_result));
        ControllerAction action = {0};
        CHECK(browser_engine_take_script_form_submission(engine, &action));
        CHECK(action.navigation_source == CONTROLLER_NAVIGATION_SCRIPT);
        if (route == 0) {
            CHECK(browser_engine_begin_navigation_action(engine, &action,
                                                         65536, 1000));
            BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
            for (unsigned pump = 0; pump < 256
                 && status == BROWSER_NAVIGATION_JOB_PENDING; pump++)
                status = browser_engine_pump_navigation(engine, NULL);
            CHECK(status == BROWSER_NAVIGATION_JOB_FAILED);
        } else {
            CHECK(!browser_engine_execute_action(engine, &action, 65536, 1000));
        }
        CHECK(strstr(browser_engine_last_error(engine), "private network") != NULL);
    }
    /* The PSP can retry a deferred location navigation after a startup
       allocation failure. That retry must retain the public initiator even
       though the first attempt consumed the pending request context. */
    CHECK(browser_engine_commit_html(engine, "https://public.example/page",
        form_page, strlen(form_page), true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    char script[512];
    snprintf(script, sizeof(script), "location.href='%s'", url);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        script, "<script-local-location>", &navigation->page.script_result));
    char script_url[NAVIGATION_URL_LIMIT] = {0};
    bool record_history = false;
    CHECK(browser_engine_take_script_navigation(engine, script_url,
        sizeof(script_url), &record_history)
        && strcmp(script_url, url) == 0);
    BrowserScriptNavigationAttribution attribution = {0};
    CHECK(browser_engine_capture_script_navigation_attribution(
        engine, &attribution)
        && strcmp(attribution.initiator_url,
                  "https://public.example/page") == 0);
    /* Exhaust optional owners first so the injected failure reaches the
       caller rather than being recovered by the internal GET retry. */
    CHECK(browser_engine_reclaim_optional_memory(engine, NULL));
    budget_inject_failure_after(navigation->budget, 1u);
    bool started = browser_engine_begin_navigation_url(
        engine, script_url, 65536, 1000, record_history);
    budget_clear_failure_injection(navigation->budget);
    CHECK(!started && navigation->intent.initiator_url[0] == '\0');
    browser_engine_restore_script_navigation_attribution(
        engine, &attribution);
    /* Now exercise that retry too. It must keep the restored initiator. */
    CHECK(browser_session_cache_put(browser_engine_session(engine),
        "https://public.example/cache", (const unsigned char *)form_page, strlen(form_page)));
    size_t injected = navigation->budget->injected_failure_count;
    budget_inject_failure_after(navigation->budget, 1u);
    started = browser_engine_begin_navigation_url(
        engine, script_url, 65536, 1000, record_history);
    budget_clear_failure_injection(navigation->budget);
    CHECK(started && navigation->budget->injected_failure_count == injected + 1);
    BrowserNavigationJobStatus script_status = BROWSER_NAVIGATION_JOB_PENDING;
    for (unsigned pump = 0; pump < 256
         && script_status == BROWSER_NAVIGATION_JOB_PENDING; pump++)
        script_status = browser_engine_pump_navigation(engine, NULL);
    CHECK(script_status == BROWSER_NAVIGATION_JOB_FAILED
        && strstr(browser_engine_last_error(engine), "private network") != NULL);
    /* Explicitly entering the local address remains allowed. */
    CHECK(browser_engine_load_url_with_limits(engine, url, 65536, 1000, true));
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics engine_metrics = {0};
    CHECK(browser_engine_metrics(engine, &engine_metrics)
        && engine_metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return true;
}

static bool portal_probe_received_nothing(Budget *budget, unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/portal-probe-count", port);
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    FetchResult result = {.budget = budget};
    bool ok = fetch_redirect(budget, url, &request, &result)
        && result.status_code == 200 && result.data != NULL
        && strstr((const char *) result.data, "requests=0;body=0") != NULL;
    fetch_result_destroy(&result);
    return ok;
}

static bool test_captive_portal_redirect_origin_isolation(
    Budget *budget, unsigned port)
{
    static const unsigned statuses[] = {301, 302, 303, 307, 308};
    static const char payload[] = "portal-secret-must-not-cross";
    char admitted_url[256];
    snprintf(admitted_url, sizeof(admitted_url),
             "http://127.0.0.1:%u/portal-redirect-301", port);
    BrowserSession session = {0};
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    CHECK(browser_session_captive_portal_begin(&session, admitted_url));

    for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i++) {
        char url[256];
        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/portal-redirect-%u",
                 port, statuses[i]);
        TilefinchRequestContext context = {
            .target_url = url,
            .initiator_url = admitted_url,
            .top_level_url = admitted_url,
            .method = "POST",
            .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .destination = TILEFINCH_DESTINATION_DOCUMENT,
            .top_level_navigation = true,
            .user_activated = true
        };
        FetchRequest transport = {
            .method = "POST",
            .body = payload,
            .body_length = sizeof(payload) - 1u,
            .content_type = "text/plain",
            .allow_http_errors = true
        };
        FetchPreparedPageRequest prepared;
        CHECK(fetch_prepare_page_request_context(
            &context, admitted_url, NULL, &session, NULL, NULL,
            &transport, &prepared, NULL));
        const FetchRequest *request = fetch_prepared_page_request(&prepared);
        CHECK(request != NULL);
        for (size_t scheduled = 0; scheduled < 2u; scheduled++) {
            FetchResult result = {.budget = budget};
            bool followed = scheduled == 0u
                ? fetch_redirect(budget, url, request, &result)
                : fetch_scheduled(budget, url, request, &result);
            CHECK(!followed);
            fetch_result_destroy(&result);
            CHECK(portal_probe_received_nothing(budget, port));
        }
    }
    browser_session_destroy(&session);
    return true;
}

static bool test_hsts_is_security_header(Budget *budget, unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/hsts-filled-final", port);
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    for (size_t mode = 0; mode < 2; mode++) {
        FetchResult result = {.budget = budget};
        bool fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        CHECK(fetched && result.status_code == 200
              && result.security.version
                     == FETCH_RESPONSE_SECURITY_METADATA_VERSION
              && result.security.hsts_state == FETCH_SECURITY_FIELD_VALID
              && result.security.hsts_max_age == 3600
              && strstr(result.response_headers,
                        "strict-transport-security:") == NULL);
        fetch_result_destroy(&result);
    }
    return true;
}

static bool hsts_redirect_validator_saw_upgrade;

static bool hsts_redirect_validator(const char *url)
{
    if (url != NULL && strncmp(url, "https://hsts.test:", 18) == 0) {
        hsts_redirect_validator_saw_upgrade = true;
    }
    return true;
}

static bool test_hsts_applies_to_scheduled_redirects(Budget *budget,
                                                     unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/hsts-redirect", port);
    BrowserSession session = {0};
    CHECK(browser_session_init(&session, budget, 64 * 1024));
    static const char hsts[] =
        "strict-transport-security: max-age=3600\n";
    CHECK(browser_session_hsts_observe(
        &session, "https://hsts.test/", hsts, sizeof(hsts) - 1u));
    TilefinchRequestContext context = {
        .target_url = url,
        .initiator_url = url,
        .top_level_url = url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE,
        .top_level_navigation = false,
        .user_activated = false
    };
    FetchRequest request = {
        .method = "GET",
        .allow_http_errors = true,
        .redirect_url_validator = hsts_redirect_validator,
        .cookie_session = &session,
        .cookie_context = &context,
        .credentials = FETCH_CREDENTIALS_INCLUDE
    };
    CHECK(fetch_request_validate(&request, NULL));

    /* The upgraded redirect intentionally reaches an HTTP-only loopback
       fixture over TLS, so transport failure is expected. The policy hook
       observes the URL after HSTS and before the connection attempt. */
    FetchResult result = {.budget = budget};
    hsts_redirect_validator_saw_upgrade = false;
    (void) fetch_redirect(budget, url, &request, &result);
    CHECK(hsts_redirect_validator_saw_upgrade);
    fetch_result_destroy(&result);

    result = (FetchResult) {.budget = budget};
    hsts_redirect_validator_saw_upgrade = false;
    (void) fetch_scheduled(budget, url, &request, &result);
    CHECK(hsts_redirect_validator_saw_upgrade);
    fetch_result_destroy(&result);
    browser_session_destroy(&session);
    return true;
}

static bool test_stylesheet_redirect_rechecks_csp(Budget *budget,
                                                  unsigned port)
{
    char document_url[256], html[512];
    snprintf(document_url, sizeof(document_url),
             "http://127.0.0.1:%u/page", port);
    snprintf(html, sizeof(html),
             "<!doctype html><link rel=stylesheet "
             "href='http://127.0.0.1:%u/stylesheet-cross'>"
             "<p id=csp-probe>blocked redirect</p>", port);
    BrowserSession session = {0};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    bool session_ready = browser_session_init(&session, budget, 64 * 1024);
    bool document_ready = session_ready
        && document_parse(&document, budget, html, strlen(html), strlen(html));
    static const char policy[] =
        "content-security-policy: style-src 'self'\n";
    bool ready = document_ready
        && tilefinch_csp_parse_response_headers(
               &document.content_security_policy, document_url,
               policy, sizeof(policy) - 1u, false)
        && stylesheet_build(&stylesheet, budget, &document, 480);
    bool loaded = ready && stylesheets_load_external_tracked_with_context(
        &document, &stylesheet, budget, document_url, document_url, "",
        4, 4096, 4096, 3000, NULL, &session, &resources, &stats);
    CHECK(loaded && stats.discovered == 1 && stats.attempted == 1
          && stats.loaded == 0 && stats.failed == 1);
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    browser_session_destroy(&session);
    return true;
}

static bool test_redirect_callback_abort_shape(Budget *budget,
                                               unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/callback-abort-shape", port);
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true
    };
    FetchResult result = {.budget = budget};
    CHECK(fetch_redirect(budget, url, &request, &result)
          && result.status_code == 200
          && strstr(result.data, "query=callback=followed") != NULL
          && strstr(result.data, "redirect-body-must-not-appear") == NULL
          && strstr(result.response_headers,
                    "x-hallmonitor-challenge:") == NULL
          && result.set_cookie_count == 3);
    fetch_result_destroy(&result);

    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64 * 1024);
    CHECK(scheduler != NULL);
    uint64_t id = fetch_scheduler_enqueue(
        scheduler, url, &request, 64 * 1024, 5000);
    bool success = false, taken = false;
    result = (FetchResult) {.budget = budget};
    for (size_t pump = 0; id != 0 && pump < 2000 && !taken; pump++) {
        (void) fetch_scheduler_pump(scheduler, 1, 4);
        taken = fetch_scheduler_take(
            scheduler, id, &success, &result);
    }
    CHECK(id != 0 && taken && success
          && result.status_code == 200
          && strstr(result.data, "query=callback=followed") != NULL
          && strstr(result.data, "redirect-body-must-not-appear") == NULL
          && result.set_cookie_count == 3);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    return true;
}

static bool test_supported_accept_encoding(Budget *budget, unsigned port)
{
    const curl_version_info_data *version =
        curl_version_info(CURLVERSION_NOW);
    long features = version == NULL ? 0 : version->features;
    bool deflate = (features & CURL_VERSION_LIBZ) != 0;
    bool brotli = false;
#if defined(CURL_VERSION_BROTLI)
    brotli = (features & CURL_VERSION_BROTLI) != 0;
#endif
    const char *encoding = deflate
        ? (brotli ? "gzip, deflate, br" : "gzip, deflate")
        : (brotli ? "br" : "identity");
    char expected[64];
    int written = snprintf(expected, sizeof(expected),
                           "encoding=%s", encoding);
    CHECK(written > 0 && (size_t) written < sizeof(expected));

    CHECK(setenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI", "1", 1) == 0);
    char url[256];
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/accept-encoding", port);
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true
    };
    FetchResult result = {.budget = budget};
    CHECK(fetch_redirect(budget, url, &request, &result)
          && result.status_code == 200
          && strcmp(result.data, expected) == 0);
    fetch_result_destroy(&result);

    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64 * 1024);
    CHECK(scheduler != NULL);
    uint64_t id = fetch_scheduler_enqueue(
        scheduler, url, &request, 64 * 1024, 5000);
    bool success = false, taken = false;
    result = (FetchResult) {.budget = budget};
    for (size_t pump = 0; id != 0 && pump < 2000 && !taken; pump++) {
        (void) fetch_scheduler_pump(scheduler, 1, 4);
        taken = fetch_scheduler_take(
            scheduler, id, &success, &result);
    }
    CHECK(id != 0 && taken && success
          && result.status_code == 200
          && strcmp(result.data, expected) == 0);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    CHECK(unsetenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI") == 0);
    return true;
}

/* RFC 3986 section 5: a Location that is a relative reference resolves
   against the URL that answered it. A SHOUTcast DNAS root answers exactly
   "Location:index.html?sid=1", with no space after the colon. Every fetch
   path follows it: the blocking transport and the scheduler, for a plain
   request and for a secure page's audio request shaped like the media
   probe (ICY status lines, a Range header, HTTP errors returned) after the
   listener allowed its unencrypted stream. That request names a public
   http:// host, reached through the loopback HTTP proxy, because loopback
   itself is trustworthy and would skip the mixed-content rules. */
static bool test_relative_location_resolves(
    Budget *budget, unsigned port, unsigned proxy_port)
{
    char url[256];
    char expected[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/dnas/", port);
    snprintf(expected, sizeof(expected),
             "http://127.0.0.1:%u/dnas/index.html?sid=1", port);
    FetchRequest plain = {.method = "GET"};
    FetchResult result = {.budget = budget};
    CHECK(fetch_redirect(budget, url, &plain, &result)
          && result.status_code == 200
          && strcmp(result.effective_url, expected) == 0
          && strstr(result.data, "sid=sid=1") != NULL);
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_scheduled(budget, url, &plain, &result)
          && result.status_code == 200
          && strcmp(result.effective_url, expected) == 0);
    fetch_result_destroy(&result);

    static const char station[] = "http://radio.invalid:8000/dnas/";
    static const char station_page[] =
        "http://radio.invalid:8000/dnas/index.html?sid=1";
    static const char document[] = "https://localhost/radio";
    char proxy[64];
    snprintf(proxy, sizeof(proxy), "http://127.0.0.1:%u", proxy_port);
    BrowserSession browser;
    CHECK(browser_session_init(&browser, budget, 64 * 1024)
          && browser_session_set_insecure_audio_site(
                 &browser, document, BROWSER_INSECURE_AUDIO_ALLOWED));
    TilefinchRequestContext context = {
        .target_url = station,
        .initiator_url = document,
        .top_level_url = document,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_AUDIO
    };
    FetchRequest transport = {
        .allow_http_errors = true,
        .accept = "audio/mpeg,audio/mp4,audio/*;q=0.9,*/*;q=0.5",
        .icy_status_line = true,
        .extra_headers = "Range: bytes=0-4095",
        .redirect_same_origin_only = false
    };
    FetchPreparedPageRequest prepared;
    CHECK(fetch_prepare_page_request_context(
        &context, document, NULL, &browser, NULL, NULL,
        &transport, &prepared, NULL));
    const FetchRequest *audio = fetch_prepared_page_request(&prepared);
    CHECK(audio != NULL && setenv("http_proxy", proxy, 1) == 0);
    bool followed[2] = {false, false};
    for (unsigned path = 0; path < 2u; path++) {
        result = (FetchResult) {.budget = budget};
        bool fetched = path == 0u
            ? fetch_redirect(budget, station, audio, &result)
            : fetch_scheduled(budget, station, audio, &result);
        followed[path] = fetched && result.status_code == 200
            && strcmp(result.effective_url, station_page) == 0;
        if (!followed[path]) {
            fprintf(stderr, "relative Location path=%u status=%ld url=%s "
                    "error=%s\n", path, result.status_code,
                    result.effective_url, result.error);
        }
        fetch_result_destroy(&result);
    }
    CHECK(unsetenv("http_proxy") == 0);
    browser_session_destroy(&browser);
    CHECK(followed[0] && followed[1]);
    return true;
}

static bool test_same_host_redirect(Budget *budget, unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/same", port);
    BrowserSession browser;
    CHECK(browser_session_init(&browser, budget, 64 * 1024)
          && browser_session_cookie_set_http(
              &browser, url, "secret=initial; Path=/"));
    TilefinchRequestContext cookie_context = {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true
    };
    FetchRequest request = {
        .method = "GET", .cookie = "secret=initial",
        .origin = "http://origin.example",
        .allow_http_errors = true,
        .cookie_session = &browser,
        .cookie_context = &cookie_context
    };
    FetchResult result = {.budget = budget};
    CHECK(fetch_redirect(budget, url, &request, &result));
    CHECK(result.status_code == 200
          && strcmp(result.etag, "\"final\"") == 0
          && result.critical_ch[0] == '\0'
          && strstr(result.response_headers, "x-hop: final\n") != NULL
          && strstr(result.response_headers, "x-intermediate:") == NULL
          && strstr(result.data, "method=GET") != NULL
          && strstr(result.data, "secret=initial") != NULL
          && strstr(result.data, "hop=seen") != NULL
          && strstr(result.data, "origin=http://origin.example") != NULL
          && strstr(result.data, "redirect-body-must-not-appear") == NULL
          && result.set_cookie_count == 2
          && strstr(fetch_set_cookie_url(&result, 0, ""), "/same") != NULL
          && strstr(fetch_set_cookie_url(&result, 1, ""), "/final") != NULL);
    fetch_result_destroy(&result);

    StreamProbe probe = {0};
    FetchStreamOptions stream = {
        .on_headers = stream_headers,
        .on_body = stream_body,
        .opaque = &probe
    };
    FetchStreamMetrics metrics;
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_request_stream_cancelable(
              budget, url, &request, 64 * 1024, 5000, NULL, NULL, &stream,
              &metrics, &result)
          && probe.header_calls == 1
          && metrics.headers_delivered
          && strstr(probe.body, "method=GET") != NULL
          && strstr(probe.body, "redirect-body-must-not-appear") == NULL);
    fetch_result_destroy(&result);
    browser_session_destroy(&browser);
    return true;
}

static bool redirect_only_same_path(const char *url)
{
    return url != NULL && strstr(url, "/same") != NULL;
}

static bool test_redirect_url_validator(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    char url[256];
    int written = snprintf(
        url, sizeof(url), "http://127.0.0.1:%u/same", port);
    CHECK(written > 0 && (size_t) written < sizeof(url));
    FetchRequest request = {
        .method = "GET",
        .allow_http_errors = true,
        .credentials = FETCH_CREDENTIALS_OMIT,
        .redirect_url_validator = redirect_only_same_path
    };
    FetchResult result = {.budget = budget};
    CHECK(!fetch_redirect(budget, url, &request, &result));
    fetch_result_destroy(&result);

    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_scheduled(budget, url, &request, &result));
    fetch_result_destroy(&result);

    written = snprintf(
        url, sizeof(url), "http://127.0.0.1:%u/final", port);
    CHECK(written > 0 && (size_t) written < sizeof(url));
    result = (FetchResult) {.budget = budget};
    CHECK(!fetch_redirect(budget, url, &request, &result));
    fetch_result_destroy(&result);
    return budget->current == baseline;
}

static bool test_single_hop_redirect_boundary(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    char url[256];
    int written = snprintf(
        url, sizeof(url), "http://127.0.0.1:%u/same", port);
    CHECK(written > 0 && (size_t) written < sizeof(url));
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true,
        .credentials = FETCH_CREDENTIALS_OMIT
    };
    FetchResult result = {.budget = budget};
    CHECK(fetch_request_single_hop(
              budget, url, &request, 64u * 1024u, 5000, &result)
          && result.status_code == 302
          && strcmp(result.effective_url, url) == 0
          && strcmp(result.etag, "\"intermediate\"") == 0
          && strstr(result.response_headers, "location: /final\n") != NULL
          && strstr(result.response_headers,
                    "x-intermediate: must-not-survive\n") != NULL
          && strstr(result.data, "redirect-body-must-not-appear") != NULL
          && result.set_cookie_count == 0);
    fetch_result_destroy(&result);

    written = snprintf(
        url, sizeof(url), "http://127.0.0.1:%u/head", port);
    CHECK(written > 0 && (size_t) written < sizeof(url));
    request.method = "HEAD";
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_request_single_hop(
              budget, url, &request, 64u * 1024u, 5000, &result)
          && result.status_code == 200
          && strcmp(result.effective_url, url) == 0
          && result.length == 0 && result.data != NULL
          && result.data[0] == '\0');
    fetch_result_destroy(&result);

    /* A real one-hop request must allocate, validate and release a serialized
       extra-header line. Refuse each Budget allocation in that transaction,
       then verify a fresh request and the shared owner still work. */
    request.method = "GET";
    request.extra_headers = "X-Tilefinch-Test: bounded";
    size_t before = budget->allocation_count;
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_request_single_hop(
              budget, url, &request, 64u * 1024u, 5000, &result));
    fetch_result_destroy(&result);
    size_t attempts = budget->allocation_count - before;
    CHECK(attempts > 0 && attempts < 128 && budget->current == baseline);
    for (size_t point = 0; point < attempts; point++) {
        result = (FetchResult) {.budget = budget};
        budget_inject_failure_after(budget, point);
        (void) fetch_request_single_hop(
            budget, url, &request, 64u * 1024u, 5000, &result);
        budget_clear_failure_injection(budget);
        fetch_result_destroy(&result);
        CHECK(budget->current == baseline);
    }
    result = (FetchResult) {.budget = budget};
    CHECK(fetch_request_single_hop(
              budget, url, &request, 64u * 1024u, 5000, &result));
    fetch_result_destroy(&result);
    return budget->current == baseline;
}

static bool test_logical_url_fragments(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    static const struct {
        const char *request_path;
        const char *effective_path;
        const char *query_marker;
    } cases[] = {
        {"/final#client", "/final#client", "query="},
        {"/fragment-inherit#client",
         "/final?fragment=inherit#client", "query=fragment=inherit"},
        {"/fragment-replace#client",
         "/final?fragment=replace#server", "query=fragment=replace"},
        {"/fragment-empty#client",
         "/final?fragment=empty#", "query=fragment=empty"},
        {"/fragment-chain-start#client",
         "/final?fragment=chain#middle", "query=fragment=chain"},
    };
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    for (size_t mode = 0; mode < 2; mode++) {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            char url[256], expected[256];
            int url_written = snprintf(
                url, sizeof(url), "http://127.0.0.1:%u%s",
                port, cases[i].request_path);
            int expected_written = snprintf(
                expected, sizeof(expected), "http://127.0.0.1:%u%s",
                port, cases[i].effective_path);
            CHECK(url_written > 0 && (size_t) url_written < sizeof(url)
                  && expected_written > 0
                  && (size_t) expected_written < sizeof(expected));
            FetchResult result = {.budget = budget};
            bool fetched = mode == 0
                ? fetch_redirect(budget, url, &request, &result)
                : fetch_scheduled(budget, url, &request, &result);
            CHECK(fetched && result.status_code == 200
                  && strcmp(result.effective_url, expected) == 0
                  && strstr(result.data, cases[i].query_marker) != NULL
                  && strstr(result.data, "wire-fragment=0") != NULL
                  && response_cookie_urls_are_fragmentless(&result));
            fetch_result_destroy(&result);
        }
    }
    return budget->current == baseline;
}

static bool test_redirect_referrer_policy(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    char source[256], initial_referer[256], url[256], expected_origin[256];
    int source_written = snprintf(
        source, sizeof(source),
        "http://127.0.0.1:%u/source/path?private=1#source", port);
    int referer_written = snprintf(
        initial_referer, sizeof(initial_referer),
        "http://127.0.0.1:%u/source/path?private=1", port);
    int expected_written = snprintf(
        expected_origin, sizeof(expected_origin),
        "referer=http://127.0.0.1:%u/", port);
    CHECK(source_written > 0 && (size_t) source_written < sizeof(source)
          && referer_written > 0
          && (size_t) referer_written < sizeof(initial_referer)
          && expected_written > 0
          && (size_t) expected_written < sizeof(expected_origin));

    FetchRequest request = {
        .method = "GET", .allow_http_errors = true,
        .referer = initial_referer, .referrer_source = source,
        .referrer_policy = "no-referrer"
    };
    for (size_t mode = 0; mode < 2; mode++) {
        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/referrer-policy-start#logical", port);
        FetchResult result = {.budget = budget};
        bool fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        CHECK(fetched && result.status_code == 200
              && strstr(result.data, "query=policy_middle=1") != NULL
              && strstr(result.data, expected_origin) != NULL
              && strstr(result.effective_url,
                        "/final?policy_middle=1#logical") != NULL);
        fetch_result_destroy(&result);

        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/referrer-policy-invalid", port);
        request.referer = NULL;
        result = (FetchResult) {.budget = budget};
        fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        CHECK(fetched && result.status_code == 200
              && strstr(result.data, "query=policy_invalid=1") != NULL
              && strstr(result.data, "referer=<none>") != NULL);
        fetch_result_destroy(&result);
        request.referer = initial_referer;
    }
    return budget->current == baseline;
}

static bool test_referrer_policy_metadata_helper(void)
{
    FetchResult result = {0};
    static const char headers[] =
        "content-type: text/plain\n"
        "referrer-policy: invalid-future\n"
        "Referrer-Policy: same-origin, ORIGIN, another-future-token\n";
    memcpy(result.response_headers, headers, sizeof(headers) - 1);
    result.response_headers_length = sizeof(headers) - 1;

    bool present = false;
    char policy[FETCH_REFERRER_POLICY_LIMIT];
    CHECK(fetch_response_referrer_policy(&result, &present, policy)
          && present && strcmp(policy, "origin") == 0);

    static const char invalid_headers[] =
        "referrer-policy: invalid-one, invalid-two\n";
    memcpy(result.response_headers, invalid_headers,
           sizeof(invalid_headers) - 1);
    result.response_headers_length = sizeof(invalid_headers) - 1;
    CHECK(fetch_response_referrer_policy(&result, &present, policy)
          && present && policy[0] == '\0');

    static const char absent_headers[] = "content-type: text/plain\n";
    memcpy(result.response_headers, absent_headers,
           sizeof(absent_headers) - 1);
    result.response_headers_length = sizeof(absent_headers) - 1;
    CHECK(fetch_response_referrer_policy(&result, &present, policy)
          && !present && policy[0] == '\0');
    return true;
}

static bool test_referrer_policy_beyond_header_snapshot(
    Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    char source[256], initial_referer[256], url[256];
    CHECK(snprintf(
              source, sizeof(source),
              "http://127.0.0.1:%u/source/private#source", port) > 0
          && snprintf(
                 initial_referer, sizeof(initial_referer),
                 "http://127.0.0.1:%u/source/private", port) > 0);
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true,
        .referer = initial_referer, .referrer_source = source,
        .referrer_policy = "unsafe-url"
    };
    for (size_t mode = 0; mode < 2; mode++) {
        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/referrer-policy-filled", port);
        FetchResult result = {.budget = budget};
        bool fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        CHECK(fetched && result.status_code == 200
              && strstr(result.data, "query=policy_filled=1") != NULL
              && strstr(result.data, "referer=<none>") != NULL);
        fetch_result_destroy(&result);

        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/referrer-policy-filled-final", port);
        result = (FetchResult) {.budget = budget};
        fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        bool present = false;
        char policy[FETCH_REFERRER_POLICY_LIMIT];
        CHECK(fetched && result.status_code == 200
              && result.response_referrer_policy_metadata_valid
              && fetch_response_referrer_policy(
                     &result, &present, policy)
              && present && strcmp(policy, "no-referrer") == 0
              && strstr(result.response_headers,
                        "referrer-policy:") == NULL);
        fetch_result_destroy(&result);
    }
    PolicyStreamProbe probe = {0};
    FetchStreamOptions stream = {
        .on_headers = policy_stream_headers,
        .on_body = policy_stream_body,
        .opaque = &probe
    };
    FetchStreamMetrics metrics = {0};
    snprintf(url, sizeof(url),
             "http://127.0.0.1:%u/referrer-policy-filled-final", port);
    FetchResult streamed = {.budget = budget};
    CHECK(fetch_request_stream_cancelable(
              budget, url, &request, 64 * 1024, 5000, NULL, NULL,
              &stream, &metrics, &streamed)
          && probe.header_calls == 1 && probe.policy_ok
          && probe.body_bytes == strlen("filled-policy-final"));
    fetch_result_destroy(&streamed);
    return budget->current == baseline;
}

static bool test_empty_location_reference(Budget *budget, unsigned port)
{
    size_t baseline = budget->current;
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true
    };
    for (size_t mode = 0; mode < 2; mode++) {
        char url[256], marker[64];
        snprintf(url, sizeof(url),
                 "http://127.0.0.1:%u/location-empty?mode=%zu#client",
                 port, mode);
        snprintf(marker, sizeof(marker), "query=mode=%zu", mode);
        FetchResult result = {.budget = budget};
        bool fetched = mode == 0
            ? fetch_redirect(budget, url, &request, &result)
            : fetch_scheduled(budget, url, &request, &result);
        CHECK(fetched && result.status_code == 200
              && strcmp(result.effective_url, url) == 0
              && strstr(result.data, marker) != NULL
              && strstr(result.data, "wire-fragment=0") != NULL);
        fetch_result_destroy(&result);
    }
    return budget->current == baseline;
}

static bool test_scheduled_buffered_body_is_cooperative(Budget *budget,
                                                        unsigned port)
{
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/large", port);
    FetchScheduler *scheduler = fetch_scheduler_create(
        budget, 1, 64u * 1024u);
    CHECK(scheduler != NULL);
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    uint64_t id = fetch_scheduler_enqueue(
        scheduler, url, &request, 64u * 1024u, 5000);
    CHECK(id != 0);
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 1,
        .maximum_body_bytes = 1024,
        .maximum_time_us = 100000
    };
    FetchResult result = {.budget = budget};
    bool success = false, taken = false, bounded = true, yielded = false;
    size_t pump_count = 0;
    for (; pump_count < 512 && !taken; pump_count++) {
        FetchPumpMetrics metrics;
        (void) fetch_scheduler_pump_bounded(
            scheduler, 1, 4, &quota, &metrics);
        bounded = bounded && metrics.body_callbacks <= 1
                  && metrics.body_bytes <= 1024;
        yielded = yielded || metrics.quota_yielded;
        taken = fetch_scheduler_take(scheduler, id, &success, &result);
    }
    CHECK(bounded && yielded && pump_count > 1 && taken && success
          && result.length == 48u * 1024u && result.data != NULL);
    for (size_t i = 0; i < result.length; i++) {
        CHECK((unsigned char) result.data[i]
              == (unsigned char) ((i * 37u + 11u) & 0xffu));
    }
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    return true;
}

/* Browser navigation, parser-discovered resources, and page fetch() calls
   own separate schedulers but share libcurl's process-global allocator.
   Exercise their maximum ordinary overlap so transport memory remains
   bounded, recoverable, and large enough for the architecture it serves. */
static bool test_overlapping_scheduler_transport_pool(Budget *budget,
                                                       unsigned port)
{
    size_t baseline = budget->current;
    char url[256];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/large", port);
    FetchRequest request = {.method = "GET", .allow_http_errors = true};
    const size_t capacities[] = {1, 4, 4};
    FetchScheduler *schedulers[3] = {0};
    uint64_t ids[3][4] = {{0}};
    bool taken[3][4] = {{false}};
    size_t expected = 0;
    for (size_t group = 0; group < 3; group++) {
        schedulers[group] = fetch_scheduler_create(
            budget, capacities[group], capacities[group] * 64u * 1024u);
        CHECK(schedulers[group] != NULL);
        for (size_t item = 0; item < capacities[group]; item++) {
            ids[group][item] = fetch_scheduler_enqueue(
                schedulers[group], url, &request, 64u * 1024u, 5000);
            CHECK(ids[group][item] != 0);
            expected++;
        }
    }

    size_t completed = 0;
    for (size_t pump = 0; pump < 5000 && completed < expected; pump++) {
        for (size_t group = 0; group < 3; group++) {
            (void) fetch_scheduler_pump(
                schedulers[group], capacities[group], 1);
            for (size_t item = 0; item < capacities[group]; item++) {
                if (taken[group][item]) continue;
                bool success = false;
                FetchResult result = {.budget = budget};
                if (!fetch_scheduler_take(
                        schedulers[group], ids[group][item],
                        &success, &result)) continue;
                taken[group][item] = true;
                completed++;
                CHECK(success && result.status_code == 200
                      && result.length == 48u * 1024u);
                fetch_result_destroy(&result);
            }
        }
    }
    CHECK(completed == expected);
    for (size_t group = 0; group < 3; group++) {
        fetch_scheduler_destroy(schedulers[group]);
    }
    return budget->current == baseline;
}
