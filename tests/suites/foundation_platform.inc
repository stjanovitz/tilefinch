/* Large motion scans now span owner turns; wait for complete publication,
   not an arbitrary single tick. The small static/lifecycle tests below
   still assert their existing microtask and event ordering. */
static bool test_motion_settle(ScriptRuntime *runtime, ScriptResult *result)
{
    for (unsigned tick = 0; tick < 128; tick++) {
        if (!script_runtime_advance(runtime, 1, 16, result)
            || !script_runtime_evaluate_diagnostic(runtime,
                "pocSummary=__tilefinchRootCensus.motionScanPending?'pending':'settled'",
                "<motion-settle>", result)) return false;
        if (strcmp(result->summary, "settled") == 0) return true;
    }
    return false;
}

static bool test_cancellation_callback(void *opaque)
{
    return tilefinch_cancellation_requested(opaque);
}

static int test_psp_profile_check(int profile, void *context)
{
    const int *results = context;
    return profile >= 1 && profile <= 5 ? results[profile - 1] : -1;
}

static bool youtube_fixture_append(char *buffer, size_t capacity,
                                   size_t *length, const char *format, ...)
{
    if (buffer == NULL || length == NULL || *length >= capacity) return false;
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(
        buffer + *length, capacity - *length, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t) written >= capacity - *length) return false;
    *length += (size_t) written;
    return true;
}

static bool test_youtube_ranked_track_retention(void)
{
    char json[64u * 1024u];
    size_t length = 0;
    if (!youtube_fixture_append(
            json, sizeof(json), &length,
            "{\"playabilityStatus\":{\"status\":\"OK\"},"
            "\"videoDetails\":{\"title\":\"Bounded tracks\"},"
            "\"streamingData\":{\"adaptiveFormats\":["
            "{\"itag\":133,\"width\":426,\"height\":240,"
            "\"bitrate\":260000,\"contentLength\":\"3100\","
            "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d400d\\\"\","
            "\"url\":\"https://rr2.googlevideo.com/video.mp4\"}"))
        return false;
    static const char *const languages[22] = {
        "fr", "de", "en", "es", "it", "pt", "ja", "ko", "zh-CN",
        "zh-TW", "ru", "nl", "sv", "da", "fi", "pl", "cs", "tr",
        "id", "vi", "th", "en-US"
    };
    for (size_t at = 0; at < 22u; at++) {
        bool original = at == 21u;
        if (!youtube_fixture_append(
                json, sizeof(json), &length,
                ",{\"itag\":140,\"bitrate\":%u,"
                "\"contentLength\":\"%u\","
                "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
                "\"url\":\"https://rr3.googlevideo.com/a%zu.m4a\","
                "\"audioTrack\":{\"id\":\"%s.%zu\","
                "\"displayName\":\"Track %zu\"%s}}",
                100000u + (unsigned) at, 2000u + (unsigned) at, at,
                languages[at], at, at,
                original ? ",\"audioIsDefault\":true" : "")) return false;
    }
    if (!youtube_fixture_append(
            json, sizeof(json), &length,
            "]},\"captions\":{\"playerCaptionsTracklistRenderer\":{"
            "\"captionTracks\":[")) return false;
    for (size_t at = 0; at < 20u; at++) {
        const char *language = at == 0u ? "es"
            : at == 1u || at == 14u || at == 15u ? "en-US"
            : at == 2u ? "en" : at == 17u ? "ja"
            : languages[(at + 4u) % 22u];
        const char *id = at == 1u ? ".en-US-auto"
            : at == 14u || at == 15u ? ".en-US-human"
            : at == 17u ? ".selected-late" : NULL;
        char generated_id[32];
        if (id == NULL) {
            snprintf(generated_id, sizeof(generated_id), ".cap%zu", at);
            id = generated_id;
        }
        if (!youtube_fixture_append(
                json, sizeof(json), &length,
                "%s{\"baseUrl\":\"https://www.youtube.com/api/timedtext?"
                "v=synthetic&n=%zu\",\"languageCode\":\"%s\","
                "\"vssId\":\"%s\",\"name\":{\"simpleText\":"
                "\"Caption %zu\"}%s}",
                at == 0u ? "" : ",", at, language, id, at,
                at == 1u ? ",\"kind\":\"asr\"" : "")) return false;
    }
    if (!youtube_fixture_append(
            json, sizeof(json), &length,
            ",{\"baseUrl\":\"data:text/plain,not-caption\","
            "\"languageCode\":\"en-US\",\"vssId\":\".malformed\"}"))
        return false;
    if (!youtube_fixture_append(
            json, sizeof(json), &length, "]}}}")) return false;

    YoutubeTrackPreferences preferences = {0};
    snprintf(preferences.audio_language,
             sizeof(preferences.audio_language), "%s", "en-US");
    snprintf(preferences.caption_language,
             sizeof(preferences.caption_language), "%s", "en-US");
    snprintf(preferences.alternate_language,
             sizeof(preferences.alternate_language), "%s", "es");
    YoutubeStream stream;
    YoutubeCaptionCatalog caption_catalog;
    char error[256];
    if (!youtube_parse_player_response_with_preferences_and_caption_catalog(
            json, length, "ranked", 240, &preferences,
            &stream, &caption_catalog, error, sizeof(error))
        || stream.audio_track_count != MEDIA_TRACK_LIMIT
        || stream.captions.count != MEDIA_TRACK_LIMIT
        || strcmp(stream.audio_tracks[0].id, "en-US.21") != 0
        || strcmp(stream.audio_tracks[1].id, "en.2") != 0
        || strcmp(stream.audio_tracks[2].id, "es.3") != 0
        || strcmp(stream.captions.tracks[0].id, ".en-US-human") != 0
        || strcmp(stream.captions.tracks[1].id, ".en-US-auto") != 0
        || strcmp(stream.captions.tracks[2].id, ".cap2") != 0
        || caption_catalog.count != MEDIA_TRACK_LIMIT
        || stream.captions.selected != -1
        || stream.captions.url[0] != '\0') return false;
    const char *human_url = youtube_caption_catalog_url(
        &caption_catalog, ".en-US-human");
    const char *automatic_url = youtube_caption_catalog_url(
        &caption_catalog, ".en-US-auto");
    if (human_url == NULL || strstr(human_url, "n=14") == NULL
        || automatic_url == NULL
        || strstr(automatic_url, "n=1") == NULL) return false;

    snprintf(preferences.audio_track_id,
             sizeof(preferences.audio_track_id), "%s", "fr.0");
    if (!youtube_parse_player_response_with_preferences(
            json, length, "audio-reopen", 240, &preferences,
            &stream, error, sizeof(error))
        || stream.selected_audio_track != 0
        || strcmp(stream.audio_tracks[0].id, "fr.0") != 0
        || strstr(stream.audio_url, "a0.m4a") == NULL) return false;
    preferences.audio_track_id[0] = '\0';

    preferences.prefer_original_audio = true;
    preferences.audio_language[0] = '\0';
    preferences.caption_same_as_audio = true;
    preferences.caption_language[0] = '\0';
    if (!youtube_parse_player_response_with_preferences(
            json, length, "original", 240, &preferences,
            &stream, error, sizeof(error))
        || strcmp(stream.audio_tracks[0].id, "en-US.21") != 0
        || strcmp(stream.captions.tracks[0].id, ".en-US-human") != 0)
        return false;

    snprintf(preferences.caption_track_id,
             sizeof(preferences.caption_track_id), "%s", ".selected-late");
    if (!youtube_parse_player_response_with_preferences(
            json, length, "reopen", 240, &preferences,
            &stream, error, sizeof(error))
        || stream.captions.selected != 0
        || strcmp(stream.captions.tracks[0].id, ".selected-late") != 0
        || strstr(stream.captions.url, "n=17") == NULL) return false;

    memset(&preferences, 0, sizeof(preferences));
    snprintf(preferences.audio_language,
             sizeof(preferences.audio_language), "%s", "zz-ZZ");
    snprintf(preferences.caption_language,
             sizeof(preferences.caption_language), "%s", "zz-ZZ");
    return youtube_parse_player_response_with_preferences(
               json, length, "missing", 240, &preferences,
               &stream, error, sizeof(error))
        && stream.captions.selected == -1
        && stream.captions.url[0] == '\0';
}

static bool test_psp_network_reinitialization_policy(void)
{
    static const struct {
        PspNetworkInitService service;
        int existing;
    } cases[] = {
        {PSP_NETWORK_INIT_CORE, (int) PSP_NETWORK_CORE_NOT_TERMINATED},
        {PSP_NETWORK_INIT_INET,
         (int) PSP_NETWORK_INET_ALREADY_INITIALIZED},
        {PSP_NETWORK_INIT_RESOLVER,
         (int) PSP_NETWORK_RESOLVER_NOT_TERMINATED},
        {PSP_NETWORK_INIT_APCTL,
         (int) PSP_NETWORK_APCTL_ALREADY_INITIALIZED}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bool adopted = true;
        if (!psp_network_init_result_usable(cases[i].service, 0, &adopted)
            || adopted) return false;
        adopted = false;
        if (!psp_network_init_result_usable(
                cases[i].service, cases[i].existing, &adopted)
            || !adopted) return false;
        adopted = true;
        if (psp_network_init_result_usable(
                cases[i].service, -123, &adopted) || adopted) return false;
        for (size_t other = 0;
             other < sizeof(cases) / sizeof(cases[0]); other++) {
            if (other == i) continue;
            if (psp_network_init_result_usable(
                    cases[i].service, cases[other].existing, NULL))
                return false;
        }
    }
    if (psp_network_apctl_state_is_associating(0)
        || psp_network_apctl_state_is_associating(1)
        || !psp_network_apctl_state_is_associating(2)
        || !psp_network_apctl_state_is_associating(3)
        || psp_network_apctl_state_is_associating(4)
        || !psp_network_apctl_state_is_associating(5)
        || !psp_network_apctl_state_is_associating(6)
        || psp_network_apctl_state_is_associating(7)) return false;
    /* A stuck firmware lookup is stopped once, only after the hard bound,
       and across a wrap of the millisecond clock. */
    if (psp_network_dns_lookup_overdue(false, 0u, 60000u, false)
        || psp_network_dns_lookup_overdue(true, 1000u, 3999u, false)
        || !psp_network_dns_lookup_overdue(true, 1000u, 4000u, false)
        || psp_network_dns_lookup_overdue(true, 1000u, 9000u, true)
        || !psp_network_dns_lookup_overdue(
               true, UINT32_MAX - 1000u, 2000u, false)
        || psp_network_dns_lookup_overdue(
               true, UINT32_MAX - 1000u, 1000u, false)) return false;
    /* Navigation watchdog: a load that keeps progressing survives past the
       old one-minute total; 30 s without progress, or the cap, expires. */
    {
        PspNavigationWatchdog watchdog;
        psp_navigation_watchdog_start(&watchdog, 1000u, 5u);
        uint64_t at = 1000u;
        size_t units = 5u;
        bool expired = false;
        for (int step = 0; step < 9 && !expired; step++) {
            at += 10000000u;
            units += 100u;
            expired = psp_navigation_watchdog_expired(&watchdog, at, units);
        }
        if (expired) return false;
        if (psp_navigation_watchdog_expired(
                &watchdog, at + PSP_NAVIGATION_STALL_US - 1u, units)
            || !psp_navigation_watchdog_expired(
                   &watchdog, at + PSP_NAVIGATION_STALL_US, units)) return false;
        psp_navigation_watchdog_start(&watchdog, 0u, 0u);
        units = 0u;
        for (uint64_t t = 1000000u; t < PSP_NAVIGATION_CAP_US;
             t += 1000000u) {
            if (psp_navigation_watchdog_expired(&watchdog, t, ++units))
                return false;
        }
        if (!psp_navigation_watchdog_expired(
                &watchdog, PSP_NAVIGATION_CAP_US, ++units)) return false;
        /* A page dialog's open time is paused out of the stall and the
           cap: ten minutes on an alert does not cancel the load. */
        psp_navigation_watchdog_start(&watchdog, 1000u, 0u);
        psp_navigation_watchdog_pause(&watchdog, 600000000u);
        if (psp_navigation_watchdog_expired(
                &watchdog, 1000u + 600000000u + PSP_NAVIGATION_STALL_US - 1u,
                0u)
            || !psp_navigation_watchdog_expired(
                   &watchdog, 1000u + 600000000u + PSP_NAVIGATION_STALL_US,
                   0u)) return false;
        psp_navigation_watchdog_start(&watchdog, 1000u, 0u);
        psp_navigation_watchdog_pause(&watchdog, 600000000u);
        units = 0u;
        for (uint64_t t = 1000000u; t < PSP_NAVIGATION_CAP_US;
             t += 1000000u) {
            if (psp_navigation_watchdog_expired(
                    &watchdog, 1000u + 600000000u + t, ++units))
                return false;
        }
        if (!psp_navigation_watchdog_expired(
                &watchdog, 1000u + 600000000u + PSP_NAVIGATION_CAP_US,
                ++units)) return false;
        /* A clock read before the pause began never wraps. */
        if (psp_navigation_watchdog_expired(&watchdog, 1000u, units))
            return false;
        /* The PSP app counts a load's progress_units plus its
           parser_progress_units. A parser still working through delivered
           bytes keeps the load alive for a minute while the transport's
           count stands still; 30 s after both stop, it expires. */
        size_t transport = 4096u, parser = 0u;
        psp_navigation_watchdog_start(&watchdog, 1000u, transport + parser);
        at = 1000u;
        for (int step = 0; step < 12; step++) {
            at += 5000000u;
            parser += 512u;
            if (psp_navigation_watchdog_expired(
                    &watchdog, at, transport + parser)) return false;
        }
        if (psp_navigation_watchdog_expired(
                &watchdog, at + PSP_NAVIGATION_STALL_US - 1u,
                transport + parser)
            || !psp_navigation_watchdog_expired(
                   &watchdog, at + PSP_NAVIGATION_STALL_US,
                   transport + parser)) return false;
    }
    /* Wi-Fi join retry. An attempt that dropped back to DISCONNECTED is
       reissued after a one-second pause; a Connect that never started
       after five seconds is reissued; a stuck step is disconnected. */
    if (psp_network_join_action(0, true, 3184000u, 999999u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(0, true, 4184000u, 1000000u, 1u)
            != PSP_NETWORK_JOIN_CONNECT
        || psp_network_join_action(0, false, 4999999u, 4999999u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(0, false, 5000000u, 5000000u, 1u)
            != PSP_NETWORK_JOIN_CONNECT
        || psp_network_join_action(6, true, 12000000u, 9999999u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(6, true, 13000000u, 10000000u, 1u)
            != PSP_NETWORK_JOIN_DISCONNECT
        || psp_network_join_action(2, true, 11000000u, 10000000u, 2u)
            != PSP_NETWORK_JOIN_DISCONNECT
        || psp_network_join_action(5, true, 11000000u, 10000000u, 1u)
            != PSP_NETWORK_JOIN_DISCONNECT
        || psp_network_join_action(3, true, 20000000u, 14999999u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(3, true, 20000000u, 15000000u, 1u)
            != PSP_NETWORK_JOIN_DISCONNECT
        /* SCANNING and GOT_IP are never acted on. */
        || psp_network_join_action(1, false, 40000000u, 40000000u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(4, true, 40000000u, 40000000u, 1u)
            != PSP_NETWORK_JOIN_WAIT
        /* The attempt budget is finite, and nothing happens before the
           first Connect. */
        || psp_network_join_action(
               0, true, 40000000u, 40000000u, PSP_NETWORK_JOIN_ATTEMPTS)
            != PSP_NETWORK_JOIN_WAIT
        || psp_network_join_action(0, false, 40000000u, 40000000u, 0u)
            != PSP_NETWORK_JOIN_WAIT) return false;
    /* Every retry fits inside the 45 s connect deadline: the worst case is
       two stalled key exchanges, each reset after 3 s + 10 s, a pause, and
       a third join that needs its ordinary 5 s. */
    if (2u * (3000000u + PSP_NETWORK_JOIN_STEP_STALL_US
              + PSP_NETWORK_JOIN_RETRY_PAUSE_US) + 5000000u > 45000000u)
        return false;
    /* Only a guard-stopped lookup is retried, and only once. */
    if (!psp_network_dns_should_retry(false, true, 0u)
        || psp_network_dns_should_retry(false, true, 1u)
        || psp_network_dns_should_retry(false, false, 0u)
        || psp_network_dns_should_retry(true, true, 0u)) return false;
    const int profile_results[] = {-1, -1, 0, -1, 0};
    if (psp_network_first_fallback_profile(
            1, 5, test_psp_profile_check,
            (void *) profile_results) != 3
        || psp_network_first_fallback_profile(
               3, 5, test_psp_profile_check,
               (void *) profile_results) != 5
        || psp_network_first_fallback_profile(
               5, 2, test_psp_profile_check,
               (void *) profile_results) != 0
        || psp_network_first_fallback_profile(
               0, 5, test_psp_profile_check,
               (void *) profile_results) != 0
        || psp_network_next_saved_profile(
               3, 5, 1, test_psp_profile_check,
               (void *) profile_results) != 5
        || psp_network_next_saved_profile(
               3, 5, -1, test_psp_profile_check,
               (void *) profile_results) != 5
        || psp_network_next_saved_profile(
               5, 5, 1, test_psp_profile_check,
               (void *) profile_results) != 3
        || psp_network_next_saved_profile(
               3, 5, 0, test_psp_profile_check,
               (void *) profile_results) != 0) return false;
    return true;
}

static bool test_youtube_player_response_parser(void)
{
    if (!youtube_watch_url_supported(
            "https://www.youtube.com/watch?v=TFTEST00001")
        || !youtube_watch_url_supported(
            "https://youtu.be/TFTEST00001?t=3")
        || youtube_watch_url_supported("http://youtu.be/TFTEST00001")
        || youtube_watch_url_supported("https://youtube.com/")
        || youtube_watch_url_supported(
               "https://notyoutube.com/watch?v=TFTEST00001")) {
        return false;
    }
    if (!youtube_media_url_supported(
            "https://rr1---sn.example.googlevideo.com/videoplayback")
        || !youtube_media_url_supported(
            "https://googlevideo.com/videoplayback")
        || youtube_media_url_supported(
            "http://rr1---sn.example.googlevideo.com/videoplayback")
        || youtube_media_url_supported(
            "https://evilgooglevideo.com/videoplayback")
        || youtube_media_url_supported(
            "https://googlevideo.com.evil.test/videoplayback")) {
        return false;
    }
    YoutubeStream direct = {
        .content_length = 2u * 1024u * 1024u,
        .audio_content_length = 2u * 1024u * 1024u,
        .split_streams = true
    };
    if (!youtube_direct_delivery_admitted("IOS", &direct)
        || !youtube_direct_delivery_admitted("VISIONOS", &direct)
        || !youtube_direct_delivery_admitted(
               "WEB_EMBEDDED_PLAYER", &direct)
        || youtube_direct_delivery_admitted("ANDROID_VR", &direct)
        || youtube_direct_delivery_admitted("UNKNOWN", &direct)) {
        return false;
    }
    direct.content_length++;
    if (youtube_direct_delivery_admitted("IOS", &direct)
        || !youtube_direct_delivery_admitted("VISIONOS", &direct)
        || !youtube_direct_delivery_admitted(
               "WEB_EMBEDDED_PLAYER", &direct)) {
        return false;
    }
    direct.content_length--;
    direct.audio_content_length++;
    if (youtube_direct_delivery_admitted("IOS", &direct)
        || !youtube_direct_delivery_admitted("VISIONOS", &direct)) {
        return false;
    }
    if (youtube_playability_is_globally_terminal(
            YOUTUBE_PLAYABILITY_UNAVAILABLE)
        || youtube_playability_is_globally_terminal(
               YOUTUBE_PLAYABILITY_LOGIN_REQUIRED)
        || youtube_playability_is_globally_terminal(
               YOUTUBE_PLAYABILITY_AGE_RESTRICTED)
        || !youtube_playability_is_globally_terminal(
               YOUTUBE_PLAYABILITY_REGION_BLOCKED)
        || !youtube_playability_is_globally_terminal(
               YOUTUBE_PLAYABILITY_LIVE_UNSUPPORTED)
        || !youtube_playability_is_globally_terminal(
               YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED)) {
        return false;
    }
    Budget cancellation_budget;
    budget_init(&cancellation_budget, 512 * 1024);
    BrowserSession cancellation_session;
    TilefinchCancellation cancellation;
    tilefinch_cancellation_init(&cancellation);
    tilefinch_cancellation_request(&cancellation);
    YoutubeStream cancelled_stream = {0};
    char cancelled_error[128] = {0};
    bool cancellation_session_ready = browser_session_init(
        &cancellation_session, &cancellation_budget, 4096);
    if (!cancellation_session_ready
        || youtube_resolve_progressive_mp4_cancelable(
               &cancellation_budget, &cancellation_session,
               "https://www.youtube.com/watch?v=TFTEST00001",
               240, 30000, test_cancellation_callback, &cancellation,
               &cancelled_stream, cancelled_error,
               sizeof(cancelled_error))
        || strstr(cancelled_error, "cancelled") == NULL) {
        if (cancellation_session_ready)
            browser_session_destroy(&cancellation_session);
        return false;
    }
    browser_session_destroy(&cancellation_session);
    if (cancellation_budget.current != 0) return false;
    static const char response[] =
        "{\"videoDetails\":{\"title\":\"Fixture \\u0076ideo\","
        "\"isLiveContent\":true},"
        "\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/archive.m3u8\","
        "\"formats\":["
        "{\"height\":144,\"url\":\"https:\\/\\/rr1.googlevideo.com\\/low.mp4?"
        "a=1\\u0026b=2\",\"mimeType\":\"video\\/mp4; codecs=\\\""
        "avc1.4d400c, mp4a.40.2\\\"\",\"width\":256,\"itag\":17,"
        "\"bitrate\":100,\"approxDurationMs\":\"19000\","
        "\"contentLength\":\"1000\"},"
        "{\"contentLength\":\"2000\",\"bitrate\":200,\"itag\":18,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\",\"url\":\"https://rr2.googlevideo.com/chosen.mp4\","
        "\"approxDurationMs\":\"18950\",\"height\":240,\"width\":320},"
        "{\"itag\":22,\"width\":1280,\"height\":720,\"bitrate\":900,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.64001f, "
        "mp4a.40.2\\\"\",\"url\":\"https://rr3.googlevideo.com/too-high.mp4\"},"
        "{\"itag\":134,\"width\":320,\"height\":240,\"bitrate\":300,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d4015\\\"\","
        "\"url\":\"https://rr4.googlevideo.com/video-only.mp4\"}]}}";
    YoutubeStream stream;
    char error[256];
    if (!youtube_parse_player_response(
            response, strlen(response), "TFTEST00001", 360,
            &stream, error, sizeof(error))) {
        fprintf(stderr, "youtube parser: %s\n", error);
        return false;
    }
    if (strcmp(stream.video_id, "TFTEST00001") != 0
        || strcmp(stream.title, "Fixture video") != 0
        || strcmp(stream.media_url,
                  "https://rr2.googlevideo.com/chosen.mp4") != 0
        || stream.itag != 18 || stream.width != 320 || stream.height != 240
        || stream.duration_ms != 18950 || stream.content_length != 2000
        || stream.bitrate != 200) return false;

    /* Keys are found by their decoded spelling: an escaped key still
       matches, and key text inside another string's escaped quotes does
       not. */
    static const char escaped_keys[] =
        "{\"note\":\"see \\\"streamingData\\\":{\\\"formats\\\":[]}\","
        "\"\\u0070layabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":["
        "{\"contentLength\":\"2000\",\"bitrate\":200,\"itag\":18,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\",\"url\":\"https://rr2.googlevideo.com/escaped.mp4\","
        "\"approxDurationMs\":\"18950\",\"height\":240,\"width\":320}]}}";
    if (!youtube_parse_player_response(
            escaped_keys, strlen(escaped_keys), "TFTEST00002", 360,
            &stream, error, sizeof(error))) {
        fprintf(stderr, "youtube escaped keys: %s\n", error);
        return false;
    }
    if (strcmp(stream.media_url,
               "https://rr2.googlevideo.com/escaped.mp4") != 0) {
        fprintf(stderr, "youtube escaped keys url: %s\n", stream.media_url);
        return false;
    }

    static const char adaptive[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"title\":\"Fixture artist (테스트)\"},"
        "\"streamingData\":{\"formats\":["
        "{\"itag\":18,\"width\":540,\"height\":360,\"bitrate\":700,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\",\"url\":\"https://rr1.googlevideo.com/360.mp4\"}],"
        "\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":360,\"height\":240,\"bitrate\":260,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"3100\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d400d\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/video-240.mp4\"},"
        "{\"itag\":134,\"width\":640,\"height\":360,\"bitrate\":620,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"5100\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/video-360.mp4\"},"
        "{\"itag\":136,\"width\":640,\"height\":360,\"bitrate\":900,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"5200\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.64001e\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/high-360.mp4\"},"
        "{\"itag\":137,\"width\":640,\"height\":360,\"bitrate\":800,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"5200\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/baseline-wide.mp4\"},"
        "{\"itag\":138,\"width\":640,\"height\":360,\"bitrate\":700,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"5200\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401f\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/level31-360.mp4\"},"
        "{\"itag\":139,\"width\":640,\"height\":360,\"bitrate\":1000,"
        "\"approxDurationMs\":\"19000\",\"contentLength\":\"5200\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/truncated-codec.mp4\"},"
        "{\"itag\":135,\"width\":640,\"height\":360,\"bitrate\":999,"
        "\"approxDurationMs\":\"19000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/unsized-video.mp4\"},"
        "{\"itag\":258,\"bitrate\":384000,\"audioChannels\":6,"
        "\"approxDurationMs\":\"19040\",\"contentLength\":\"2400\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/surround.m4a\"},"
        "{\"itag\":139,\"bitrate\":256000,\"audioChannels\":2,"
        "\"approxDurationMs\":\"19040\",\"contentLength\":\"1800\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.5\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/he-aac.m4a\"},"
        "{\"itag\":141,\"bitrate\":384000,\"audioChannels\":2,"
        "\"approxDurationMs\":\"19040\",\"contentLength\":\"2000\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.29\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/he-aac-v2.m4a\"},"
        "{\"itag\":140,\"bitrate\":129000,\"approxDurationMs\":\"19040\","
        "\"contentLength\":\"1200\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/audio.m4a\"}]}}";
    if (!youtube_parse_player_response(
            adaptive, strlen(adaptive), "-bC4iak3kxg", 240,
            &stream, error, sizeof(error))
        || !stream.split_streams || stream.itag != 133
        || stream.audio_itag != 140 || stream.width != 360
        || stream.height != 240 || stream.duration_ms != 19040
        || stream.content_length != 3100
        || stream.audio_content_length != 1200
        || strcmp(
               stream.media_url,
               "https://rr2.googlevideo.com/video-240.mp4") != 0
        || strcmp(
               stream.audio_url,
               "https://rr3.googlevideo.com/audio.m4a") != 0) return false;
    if (!youtube_parse_player_response(
            adaptive, strlen(adaptive), "-bC4iak3kxg", 360,
            &stream, error, sizeof(error))
        || !stream.split_streams || stream.itag != 134
        || stream.audio_itag != 140 || stream.width != 640
        || stream.height != 360 || stream.content_length != 5100
        || strcmp(
               stream.media_url,
               "https://rr2.googlevideo.com/video-360.mp4") != 0)
        return false;

    static const char unsized_only[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":["
        "{\"itag\":18,\"width\":640,\"height\":360,\"bitrate\":700,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/unsized.mp4\"}]}}";
    if (youtube_parse_player_response(
            unsized_only, strlen(unsized_only), "unsizedvideo", 360,
            &stream, error, sizeof(error))
        || strstr(error, "no unciphered AVC") == NULL) {
        return false;
    }

    static const char long_inventory[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"title\":\"Long video\"},"
        "\"streamingData\":{\"formats\":["
        "{\"itag\":18,\"width\":640,\"height\":360,\"bitrate\":500,"
        "\"approxDurationMs\":\"1200000\",\"contentLength\":\"9000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\",\"url\":\"https://rr1.googlevideo.com/"
        "progressive-long.mp4\"}],\"adaptiveFormats\":["
        "{\"itag\":134,\"width\":640,\"height\":360,\"bitrate\":700,"
        "\"approxDurationMs\":\"1200000\",\"contentLength\":\"7000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/adaptive-long.mp4\"},"
        "{\"itag\":258,\"bitrate\":384000,\"audioChannels\":6,"
        "\"approxDurationMs\":\"1200000\",\"contentLength\":\"6000\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/surround-long.m4a\"},"
        "{\"itag\":140,\"bitrate\":129000,"
        "\"audioChannels\":2,"
        "\"approxDurationMs\":\"1200000\",\"contentLength\":\"3000\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/audio-long.m4a\"}]}}";
    if (!youtube_parse_player_response(
            long_inventory, strlen(long_inventory), "longvideo01", 360,
            &stream, error, sizeof(error))
        || !stream.split_streams || stream.itag != 134
        || stream.audio_itag != 140
        || stream.duration_ms != 1200000
        || strcmp(
               stream.media_url,
               "https://rr2.googlevideo.com/adaptive-long.mp4") != 0
        || strcmp(
               stream.audio_url,
               "https://rr3.googlevideo.com/audio-long.m4a") != 0) {
        return false;
    }

    static const char adaptive_only[] =
        "{\"status\":\"UNRELATED_TOP_LEVEL_VALUE\","
        "\"adaptiveFormats\":[],"
        "\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"title\":\"Adaptive only\"},"
        "\"streamingData\":{\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":426,\"height\":240,\"bitrate\":260,"
        "\"contentLength\":\"3100\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d400d\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/video-240.mp4\"},"
        "{\"itag\":140,\"bitrate\":129000,\"contentLength\":\"1200\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/audio.m4a\"}]}}";
    YoutubePlayability playability = YOUTUBE_PLAYABILITY_UNKNOWN;
    if (!youtube_parse_player_response_diagnostic(
            adaptive_only, strlen(adaptive_only), "-bC4iak3kxg", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_OK
        || !stream.split_streams || stream.itag != 133
        || stream.audio_itag != 140) {
        return false;
    }

    static const char age_restricted[] =
        "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\","
        "\"reason\":\"Sign in to confirm your age\"}}";
    if (youtube_parse_player_response_diagnostic(
            age_restricted, strlen(age_restricted), "age", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_AGE_RESTRICTED
        || strstr(error, "playability: age-restricted") == NULL) {
        return false;
    }
    static const char bot_login[] =
        "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\","
        "\"reason\":\"Sign in to confirm you are not a bot\"}}";
    if (youtube_parse_player_response_diagnostic(
            bot_login, strlen(bot_login), "bot", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_LOGIN_REQUIRED) {
        return false;
    }
    /* A lone surrogate escape is valid JSON: an ignored member holding one
       must not turn the status into a malformed response. */
    static const char lone_surrogate[] =
        "{\"responseContext\":{\"note\":\"\\ud800\"},"
        "\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\","
        "\"reason\":\"Sign in to confirm you are not a bot \\ud83d\"}}";
    if (youtube_parse_player_response_diagnostic(
            lone_surrogate, strlen(lone_surrogate), "surrogate", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_LOGIN_REQUIRED) {
        return false;
    }
    static const char live[] =
        "{\"playabilityStatus\":{\"status\":\"OK\","
        "\"liveStreamability\":{}},"
        "\"videoDetails\":{\"isLiveContent\":true},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/live.m3u8\","
        "\"formats\":[{\"height\":240,\"width\":426,\"itag\":18,"
        "\"contentLength\":\"1000\",\"approxDurationMs\":\"10000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/transient.mp4\"}]}}";
    if (!youtube_parse_player_response_diagnostic(
            live, strlen(live), "live", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_OK
        || !stream.live_hls
        || strcmp(stream.media_url,
                  "https://manifest.googlevideo.com/live.m3u8") != 0
        || strcmp(stream.mime_type,
                  "application/vnd.apple.mpegurl") != 0) {
        return false;
    }
    static const char live_flag_only[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"isLive\":true},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/flag-live.m3u8\"}}";
    if (!youtube_parse_player_response_diagnostic(
            live_flag_only, strlen(live_flag_only), "live-flag", 240,
            &playability, &stream, error, sizeof(error))
        || !stream.live_hls
        || strstr(stream.media_url, "flag-live.m3u8") == NULL) {
        return false;
    }
    static const char upcoming[] =
        "{\"playabilityStatus\":{\"status\":\"LIVE_STREAM_OFFLINE\","
        "\"reason\":\"This premiere will begin soon\"}}";
    if (youtube_parse_player_response_diagnostic(
            upcoming, strlen(upcoming), "upcoming", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED
        || strstr(error, "has not started yet") == NULL) {
        return false;
    }
    /* Reasons are matched as phrases: "Management", "Image" and "page"
       contain "age" but are not age gates, and an ended Premiere is an
       unavailable video, not one that has not started. */
    static const struct {
        const char *json;
        YoutubePlayability expected;
    } reasons[] = {
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"This video is no longer available due to a copyright claim by "
         "Example Management\"}}", YOUTUBE_PLAYABILITY_CLIENT_REJECTED},
        {"{\"playabilityStatus\":{\"status\":\"ERROR\",\"reason\":"
         "\"This video has been removed for violating YouTube's policy "
         "(Image)\"}}", YOUTUBE_PLAYABILITY_UNAVAILABLE},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"This premiere is no longer available\"}}",
         YOUTUBE_PLAYABILITY_CLIENT_REJECTED},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"Watch this upcoming page later\"}}",
         YOUTUBE_PLAYABILITY_CLIENT_REJECTED},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"This video may be inappropriate for some users.\"}}",
         YOUTUBE_PLAYABILITY_AGE_RESTRICTED},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"This video is age-restricted\"}}",
         YOUTUBE_PLAYABILITY_AGE_RESTRICTED},
        {"{\"playabilityStatus\":{\"status\":\"AGE_CHECK_REQUIRED\"}}",
         YOUTUBE_PLAYABILITY_AGE_RESTRICTED},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"This video requires payment to watch\"}}",
         YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED},
        {"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":"
         "\"Premieres in 2 hours\",\"liveStreamability\":{"
         "\"liveStreamabilityRenderer\":{\"offlineSlate\":{}}}}}",
         YOUTUBE_PLAYABILITY_UPCOMING_UNSUPPORTED}
    };
    for (size_t at = 0; at < sizeof(reasons) / sizeof(reasons[0]); at++) {
        if (youtube_parse_player_response_diagnostic(
                reasons[at].json, strlen(reasons[at].json), "reason", 240,
                &playability, &stream, error, sizeof(error))
            || playability != reasons[at].expected) {
            fprintf(stderr, "playability reason %zu: %s\n", at, error);
            return false;
        }
    }
    /* YouTube's movies and shows: the IOS client answers OK with only a
       FairPlay HLS manifest and drmParams, and web clients list formats
       whose drmFamilies mark encrypted bytes. Neither is a format gap; an
       encrypted format is never chosen even with a plain URL, and a clear
       format next to encrypted ones still plays. */
    static const char drm_hls_only[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/movie.m3u8\","
        "\"drmParams\":\"ChA2ZDIx\"}}";
    static const char drm_formats[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"licenseInfos\":[{\"drmFamily\":\"WIDEVINE\"}],"
        "\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":426,\"height\":240,\"bitrate\":300,"
        "\"contentLength\":\"5000\",\"drmFamilies\":[\"WIDEVINE\"],"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d4015\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/locked-240.mp4\"},"
        "{\"itag\":140,\"bitrate\":129000,\"contentLength\":\"1200\","
        "\"drmFamilies\":[\"WIDEVINE\"],"
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/locked.m4a\"}]}}";
    static const char drm_beside_clear[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":["
        "{\"itag\":22,\"width\":426,\"height\":240,\"bitrate\":900,"
        "\"contentLength\":\"9000\",\"drmFamilies\":[\"FAIRPLAY\"],"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/locked.mp4\"},"
        "{\"itag\":18,\"width\":426,\"height\":240,\"bitrate\":500,"
        "\"contentLength\":\"7000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, "
        "mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/clear.mp4\"}]}}";
    const char *const drm_only[] = {drm_hls_only, drm_formats};
    for (size_t at = 0; at < 2u; at++) {
        if (youtube_parse_player_response_diagnostic(
                drm_only[at], strlen(drm_only[at]), "protected", 240,
                &playability, &stream, error, sizeof(error))
            || playability != YOUTUBE_PLAYABILITY_DRM_PROTECTED
            || strstr(error, "playability: drm-protected: ") == NULL
            || youtube_playability_is_globally_terminal(playability)) {
            fprintf(stderr, "drm response %zu: %s\n", at, error);
            return false;
        }
    }
    if (!youtube_parse_player_response_diagnostic(
            drm_beside_clear, strlen(drm_beside_clear), "mixed", 240,
            &playability, &stream, error, sizeof(error))
        || playability != YOUTUBE_PLAYABILITY_OK || stream.itag != 18
        || strstr(stream.media_url, "clear.mp4") == NULL) {
        fprintf(stderr, "drm beside clear: %s\n", error);
        return false;
    }
    /* A signature timestamp at the end of a received watch-page prefix may
       be cut short; only a terminated number is accepted. */
    static const char sts_cut[] = "ytcfg.set({\"STS\":2012";
    static const char sts_whole[] = "ytcfg.set({\"STS\":20125,\"X\":1})";
    uint64_t sts = 0;
    if (youtube_resolver_test_watch_unsigned(
            sts_cut, sizeof(sts_cut) - 1u, "STS", &sts)
        || !youtube_resolver_test_watch_unsigned(
               sts_whole, sizeof(sts_whole) - 1u, "STS", &sts)
        || sts != 20125u) {
        return false;
    }
    /* A directly deliverable stream whose URLs expire too soon reports the
       expiry, not a need for enriched context. */
    YoutubeStream direct_stream = {0}, accepted = {0};
    snprintf(direct_stream.media_url, sizeof(direct_stream.media_url), "%s",
             "https://rr1.googlevideo.com/videoplayback?expire=1");
    direct_stream.content_length = 1000u;
    if (youtube_resolver_test_accept_direct_stream(
            "IOS", &direct_stream, &accepted, error, sizeof(error))
        || strcmp(error, "format: media URL expires too soon") != 0) {
        return false;
    }
    direct_stream.content_length = 0;
    if (youtube_resolver_test_accept_direct_stream(
            "IOS", &direct_stream, &accepted, error, sizeof(error))
        || strstr(error, "requires enriched context") == NULL) {
        return false;
    }
    /* Captions come from the timed-text endpoint on the web hosts only. */
    if (!youtube_caption_url_supported(
            "https://www.youtube.com/api/timedtext?v=x&lang=en")
        || !youtube_caption_url_supported(
               "https://m.youtube.com/api/timedtext?v=x")
        || youtube_caption_url_supported(
               "https://accounts.youtube.com/api/timedtext?v=x")
        || youtube_caption_url_supported(
               "https://www.youtube.com/signin?next=%2Fapi%2Ftimedtext")
        || youtube_caption_url_supported(
               "http://www.youtube.com/api/timedtext?v=x")) {
        return false;
    }
    /* A video that is not live, whose only usable delivery is the HLS
       manifest, is not a live stream: it must not open as LIVE. */
    static const char vod_hls_only[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"isLiveContent\":false},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/vod.m3u8\","
        "\"adaptiveFormats\":[{\"itag\":243,\"width\":640,\"height\":360,"
        "\"contentLength\":\"1000\","
        "\"mimeType\":\"video/webm; codecs=\\\"vp9\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/vp9.webm\"}]}}";
    static const char vod_manifest_only[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"hlsManifestUrl\":"
        "\"https://manifest.googlevideo.com/vod.m3u8\"}}";
    memset(&stream, 0, sizeof(stream));
    if (youtube_parse_player_response_diagnostic(
            vod_hls_only, strlen(vod_hls_only), "vodhls", 240,
            &playability, &stream, error, sizeof(error))
        || stream.live_hls || strncmp(error, "format:", 7) != 0) {
        return false;
    }
    memset(&stream, 0, sizeof(stream));
    if (youtube_parse_player_response_diagnostic(
            vod_manifest_only, strlen(vod_manifest_only), "vodhls", 240,
            &playability, &stream, error, sizeof(error))
        || stream.live_hls || strncmp(error, "format:", 7) != 0) {
        return false;
    }

    static const char untrusted[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":[{\"itag\":18,\"width\":320,"
        "\"height\":240,\"contentLength\":\"2000\","
        "\"mimeType\":\"video/mp4; codecs=\\\""
        "avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"https://googlevideo.com.attacker.test/video.mp4\"}]}}";
    if (youtube_parse_player_response(
            untrusted, strlen(untrusted), "TFTEST00001", 360,
            &stream, error, sizeof(error))
        || strstr(error, "untrusted media") == NULL) return false;

    static const char localized_tracks[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"title\":\"Track fixture\"},"
        "\"streamingData\":{\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":426,\"height\":240,"
        "\"bitrate\":260,\"contentLength\":\"3100\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d400d\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/video.mp4\"},"
        "{\"itag\":140,\"bitrate\":150000,\"contentLength\":\"1400\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/en.m4a\","
        "\"audioTrack\":{\"id\":\"en.1\",\"displayName\":\"English\","
        "\"audioIsDefault\":true}},"
        "{\"itag\":140,\"bitrate\":120000,\"contentLength\":\"1300\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/es.m4a\","
        "\"audioTrack\":{\"id\":\"es.1\",\"displayName\":\"Español\"}}]},"
        "\"captions\":{\"playerCaptionsTracklistRenderer\":{"
        "\"captionTracks\":[{\"baseUrl\":"
        "\"https://www.youtube.com/api/timedtext?v=test&lang=es\","
        "\"languageCode\":\"es\",\"vssId\":\".es\","
        "\"name\":{\"runs\":[{\"text\":\"Español\"}]}}]}}}";
    YoutubeTrackPreferences track_preferences = {0};
    snprintf(track_preferences.audio_language,
             sizeof(track_preferences.audio_language), "%s", "es");
    snprintf(track_preferences.caption_track_id,
             sizeof(track_preferences.caption_track_id), "%s", ".es");
    if (!youtube_parse_player_response_with_preferences(
            localized_tracks, strlen(localized_tracks), "tracks", 240,
            &track_preferences, &stream, error, sizeof(error))
        || strcmp(stream.audio_url,
                  "https://rr3.googlevideo.com/es.m4a") != 0
        || stream.audio_track_count != 2u
        || stream.selected_audio_track < 0
        || stream.captions.count != 1u
        || strcmp(stream.captions.tracks[0].label, "Español") != 0
        || stream.captions.selected != 0
        || strstr(stream.captions.url, "fmt=vtt") == NULL) return false;

    static const char language_code_tracks[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":426,\"height\":240,"
        "\"contentLength\":\"3100\",\"mimeType\":\"video/mp4; "
        "codecs=\\\"avc1.4d400d\\\"\",\"url\":"
        "\"https://rr2.googlevideo.com/video.mp4\"},"
        "{\"itag\":140,\"contentLength\":\"1400\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/en.m4a\","
        "\"audioTrack\":{\"id\":\"en.1\"}}]},"
        "\"captions\":{\"playerCaptionsTracklistRenderer\":{"
        "\"captionTracks\":["
        "{\"baseUrl\":\"https://www.youtube.com/api/timedtext?v=x&l=ar\","
        "\"languageCode\":\"ar\",\"vssId\":\".ar\"},"
        "{\"baseUrl\":\"https://www.youtube.com/api/timedtext?v=x&l=bn\","
        "\"languageCode\":\"bn\",\"vssId\":\".bn\"},"
        "{\"baseUrl\":\"https://www.youtube.com/api/timedtext?v=x&l=en\","
        "\"languageCode\":\"en\",\"vssId\":\".en\"}]}}}";
    memset(&track_preferences, 0, sizeof(track_preferences));
    snprintf(track_preferences.caption_language,
             sizeof(track_preferences.caption_language), "%s", "ar");
    if (!youtube_parse_player_response_with_preferences(
            language_code_tracks, strlen(language_code_tracks),
            "language-labels", 240, &track_preferences,
            &stream, error, sizeof(error))
        || stream.audio_track_count != 1u
        || strcmp(stream.audio_tracks[0].label, "English") != 0
        || stream.captions.count != 3u)
        return false;
    bool saw_arabic = false, saw_bengali = false, saw_english = false;
    for (size_t at = 0; at < stream.captions.count; at++) {
        saw_arabic = saw_arabic
            || strcmp(stream.captions.tracks[at].label, "Arabic") == 0;
        saw_bengali = saw_bengali
            || strcmp(stream.captions.tracks[at].label, "Bengali") == 0;
        saw_english = saw_english
            || strcmp(stream.captions.tracks[at].label, "English") == 0;
    }
    if (!saw_arabic || !saw_bengali || !saw_english) return false;
    memset(&track_preferences, 0, sizeof(track_preferences));
    track_preferences.prefer_original_audio = true;
    if (!youtube_parse_player_response_with_preferences(
            localized_tracks, strlen(localized_tracks), "tracks", 240,
            &track_preferences, &stream, error, sizeof(error))
        || strcmp(stream.audio_url,
                  "https://rr3.googlevideo.com/en.m4a") != 0)
        return false;
    memset(&track_preferences, 0, sizeof(track_preferences));
    snprintf(track_preferences.audio_language,
             sizeof(track_preferences.audio_language), "%s", "en");
    snprintf(track_preferences.audio_track_id,
             sizeof(track_preferences.audio_track_id), "%s", "es.1");
    if (!youtube_parse_player_response_with_preferences(
            localized_tracks, strlen(localized_tracks), "tracks", 240,
            &track_preferences, &stream, error, sizeof(error))
        || strcmp(stream.audio_url,
                  "https://rr3.googlevideo.com/es.m4a") != 0)
        return false;

    static const char capped_tracks[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"adaptiveFormats\":["
        "{\"itag\":133,\"width\":426,\"height\":240,"
        "\"contentLength\":\"3100\",\"mimeType\":\"video/mp4; "
        "codecs=\\\"avc1.4d400d\\\"\",\"url\":"
        "\"https://rr2.googlevideo.com/video.mp4\"},"
        "{\"itag\":140,\"bitrate\":101000,\"contentLength\":\"1001\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a1.m4a\","
        "\"audioTrack\":{\"id\":\"en.1\"}},"
        "{\"itag\":140,\"bitrate\":102000,\"contentLength\":\"1002\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a2.m4a\","
        "\"audioTrack\":{\"id\":\"es.2\"}},"
        "{\"itag\":140,\"bitrate\":103000,\"contentLength\":\"1003\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a3.m4a\","
        "\"audioTrack\":{\"id\":\"de.3\"}},"
        "{\"itag\":140,\"bitrate\":104000,\"contentLength\":\"1004\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a4.m4a\","
        "\"audioTrack\":{\"id\":\"it.4\"}},"
        "{\"itag\":140,\"bitrate\":105000,\"contentLength\":\"1005\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a5.m4a\","
        "\"audioTrack\":{\"id\":\"pt.5\"}},"
        "{\"itag\":140,\"bitrate\":106000,\"contentLength\":\"1006\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a6.m4a\","
        "\"audioTrack\":{\"id\":\"ja.6\"}},"
        "{\"itag\":140,\"bitrate\":100000,\"contentLength\":\"1007\","
        "\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/a7.m4a\","
        "\"audioTrack\":{\"id\":\"fr.7\","
        "\"displayName\":\"Français\"}}]}}";
    memset(&track_preferences, 0, sizeof(track_preferences));
    snprintf(track_preferences.audio_track_id,
             sizeof(track_preferences.audio_track_id), "%s", "fr.7");
    if (!youtube_parse_player_response_with_preferences(
            capped_tracks, strlen(capped_tracks), "track-cap", 240,
            &track_preferences, &stream, error, sizeof(error))
        || strcmp(stream.audio_url,
                  "https://rr3.googlevideo.com/a7.m4a") != 0
        || stream.audio_track_count != MEDIA_TRACK_LIMIT
        || stream.selected_audio_track < 0
        || strcmp(stream.audio_tracks[
                      (size_t) stream.selected_audio_track].id,
                  "fr.7") != 0)
        return false;

    static const char ciphered[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":[{\"itag\":18,\"width\":320,"
        "\"height\":240,\"mimeType\":\"video/mp4; codecs=\\\""
        "avc1.42001e, mp4a.40.2\\\"\","
        "\"signatureCipher\":\"url=x%3A%2F%2Fy\"}]}}";
    return !youtube_parse_player_response(
        ciphered, strlen(ciphered), "TFTEST00001", 360,
        &stream, error, sizeof(error))
        && (strstr(error, "adaptive inventory") != NULL
            || strstr(error, "unciphered AVC") != NULL);
}

static uint64_t test_youtube_clock_skew_seconds;

/* The server issued its URLs at this wall time (2023-11-14). */
#define TEST_YOUTUBE_ISSUED_UNIX UINT64_C(1700000000)

static uint64_t test_youtube_skewed_wall_time_ns(void *context)
{
    (void) context;
    return (TEST_YOUTUBE_ISSUED_UNIX + test_youtube_clock_skew_seconds)
        * UINT64_C(1000000000);
}

static bool test_youtube_accept_issued_stream(
    uint64_t skew_seconds, const char *lifetime_member, YoutubeStream *stream,
    char *error, size_t error_size)
{
    char response[1024];
    snprintf(response, sizeof(response),
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{%s\"formats\":[{\"itag\":18,"
        "\"width\":320,\"height\":240,\"contentLength\":\"2000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/videoplayback?expire=%llu"
        "\\u0026id=x\"}]}}",
        lifetime_member,
        (unsigned long long) (TEST_YOUTUBE_ISSUED_UNIX + 6u * 3600u));
    test_youtube_clock_skew_seconds = skew_seconds;
    TilefinchPlatformServices services = {
        .wall_time_ns = test_youtube_skewed_wall_time_ns
    };
    tilefinch_platform_set_services(&services);
    static YoutubeStream resolved;
    bool ok = youtube_parse_player_response(
            response, strlen(response), "TFTEST00001", 360, &resolved,
            error, error_size)
        && youtube_resolver_test_accept_direct_stream(
            "VISIONOS", &resolved, stream, error, error_size);
    tilefinch_platform_set_services(NULL);
    return ok;
}

/* YT-05: a PSP clock ahead of real time by about a URL's lifetime (a wrong
   time zone is enough) must not reject freshly issued URLs: the response's
   own lifetime is counted on the monotonic clock. */
static bool test_youtube_stream_lifetime_ignores_device_clock(void)
{
    static YoutubeStream stream;
    char error[256] = {0};
    static const char stated[] = "\"expiresInSeconds\":\"21540\",";
    uint64_t before = tilefinch_platform_monotonic_time_ns()
        / UINT64_C(1000000000);
    for (unsigned hours = 0; hours <= 14u; hours += 7u) {
        memset(&stream, 0, sizeof(stream));
        if (!test_youtube_accept_issued_stream(
                (uint64_t) hours * 3600u, stated, &stream, error,
                sizeof(error))) {
            fprintf(stderr, "lifetime, clock +%uh: %s\n", hours, error);
            return false;
        }
        uint64_t after = tilefinch_platform_monotonic_time_ns()
            / UINT64_C(1000000000);
        if (stream.lifetime_seconds != 21540u
            || stream.expires_monotonic_s < before + 21540u
            || stream.expires_monotonic_s > after + 21540u) return false;
    }
    /* A stated lifetime inside the margin is still too short. */
    if (test_youtube_accept_issued_stream(
            0, "\"expiresInSeconds\":\"120\",", &stream, error,
            sizeof(error))
        || strcmp(error, "format: media URL expires too soon") != 0)
        return false;
    /* Without a stated lifetime the URL's expire= is the only clue. */
    if (!test_youtube_accept_issued_stream(0, "", &stream, error,
                                           sizeof(error))
        || test_youtube_accept_issued_stream(7u * 3600u, "", &stream, error,
                                             sizeof(error)))
        return false;
    return true;
}

/* YT-07: one format whose URL or MIME does not fit, or whose number is not
   plain, costs only that format; the others still resolve. */
static bool test_youtube_oversized_format_member(void)
{
    static char response[16384];
    char long_url[YOUTUBE_MEDIA_URL_CAPACITY + 64];
    int prefix = snprintf(long_url, sizeof(long_url),
        "https://rr3.googlevideo.com/videoplayback?pad=");
    memset(long_url + prefix, 'a', sizeof(long_url) - (size_t) prefix - 1u);
    long_url[sizeof(long_url) - 1u] = '\0';
    static const char usable[] =
        "{\"itag\":18,\"width\":320,\"height\":240,"
        "\"contentLength\":\"2000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr2.googlevideo.com/chosen.mp4\"}";
    const char *odd[3] = {NULL, NULL,
        "{\"itag\":22,\"width\":352,\"height\":288,"
        "\"contentLength\":-5,"
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr3.googlevideo.com/odd.mp4\"}"};
    static char long_url_format[YOUTUBE_MEDIA_URL_CAPACITY + 512];
    snprintf(long_url_format, sizeof(long_url_format),
        "{\"itag\":22,\"width\":352,\"height\":288,"
        "\"contentLength\":\"3000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001e, mp4a.40.2\\\"\","
        "\"url\":\"%s\"}", long_url);
    odd[0] = long_url_format;
    char long_mime[400];
    memset(long_mime, 'm', sizeof(long_mime) - 1u);
    long_mime[sizeof(long_mime) - 1u] = '\0';
    static char long_mime_format[1024];
    snprintf(long_mime_format, sizeof(long_mime_format),
        "{\"itag\":22,\"width\":352,\"height\":288,"
        "\"contentLength\":\"3000\",\"mimeType\":\"video/mp4; %s\","
        "\"url\":\"https://rr3.googlevideo.com/mime.mp4\"}", long_mime);
    odd[1] = long_mime_format;
    for (size_t i = 0; i < 3; i++) {
        snprintf(response, sizeof(response),
            "{\"playabilityStatus\":{\"status\":\"OK\"},"
            "\"streamingData\":{\"formats\":[%s,%s]}}", odd[i], usable);
        static YoutubeStream stream;
        char error[256] = {0};
        if (!youtube_parse_player_response(
                response, strlen(response), "TFTEST00001", 360, &stream,
                error, sizeof(error))
            || stream.itag != 18) {
            fprintf(stderr, "oversized format %zu: %s\n", i, error);
            return false;
        }
    }
    /* An inventory that is not a list is still refused. */
    static const char broken[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"streamingData\":{\"formats\":{\"itag\":18}}}";
    static YoutubeStream stream;
    char error[256] = {0};
    bool refused = !youtube_parse_player_response(
        broken, sizeof(broken) - 1u, "TFTEST00001", 360, &stream,
        error, sizeof(error));
    if (!refused || strcmp(error, "format: malformed YouTube format inventory") != 0)
        fprintf(stderr, "broken inventory: refused=%d %s\n", refused, error);
    return refused
        && strcmp(error, "format: malformed YouTube format inventory") == 0;
}

/* YT-06: the player request asks for the user's language, so the refusal
   reason arrives translated. The verdicts that have a structural marker
   must not depend on the reason's language. */
static bool test_youtube_playability_structure_outranks_language(void)
{
    static const struct {
        const char *label;
        const char *json;
        YoutubePlayability expected;
    } cases[] = {
        {"age, English",
         "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\","
         "\"reason\":\"Sign in to confirm your age\","
         "\"desktopLegacyAgeGateReason\":1}}",
         YOUTUBE_PLAYABILITY_AGE_RESTRICTED},
        {"age, French",
         "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\","
         "\"reason\":\"Connectez-vous pour confirmer votre \\u00e2ge\","
         "\"desktopLegacyAgeGateReason\":1}}",
         YOUTUBE_PLAYABILITY_AGE_RESTRICTED},
        {"payment, English",
         "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\","
         "\"reason\":\"This video requires payment to watch\","
         "\"errorScreen\":{\"playerLegacyDesktopYpcTrailerRenderer\":"
         "{\"trailerVideoId\":\"abcdefghijk\"}}}}",
         YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED},
        {"payment, German",
         "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\","
         "\"reason\":\"F\\u00fcr dieses Video ist eine Zahlung "
         "erforderlich\","
         "\"errorScreen\":{\"playerLegacyDesktopYpcTrailerRenderer\":"
         "{\"trailerVideoId\":\"abcdefghijk\"}}}}",
         YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED},
        {"payment trailer, German",
         "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\","
         "\"reason\":\"Zahlung erforderlich\","
         "\"errorScreen\":{\"ypcTrailerRenderer\":{}}}}",
         YOUTUBE_PLAYABILITY_PAYMENT_REQUIRED},
        /* No marker: a translated refusal stays a client refusal. */
        {"plain refusal, Japanese",
         "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\","
         "\"reason\":\"\\u3053\\u306e\\u52d5\\u753b\"}}",
         YOUTUBE_PLAYABILITY_CLIENT_REJECTED},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        YoutubeStream stream;
        char error[256] = {0};
        YoutubePlayability playability = YOUTUBE_PLAYABILITY_UNKNOWN;
        bool ok = youtube_parse_player_response_diagnostic(
            cases[i].json, strlen(cases[i].json), "abcdefghijk", 240,
            &playability, &stream, error, sizeof(error));
        if (ok || playability != cases[i].expected) {
            fprintf(stderr, "playability %s: got %s (%s)\n",
                    cases[i].label, youtube_playability_name(playability),
                    error);
            return false;
        }
    }
    return true;
}

/* A shared parser must not let generated-text policy affect an authored
   track, even while both documents are live and the player seeks. */
static bool test_webvtt_source_policy(void)
{
    static const unsigned char vtt[] =
        "WEBVTT\n\n"
        "00:00.000 --> 00:01.000\nA\n\n"
        "00:02.200 --> 00:03.000\nB\n\n"
        "00:04.201 --> 00:05.000\nC";
    Budget budget;
    budget_init(&budget, 128u * 1024u);
    WebVttBuilder *page = webvtt_builder_create(&budget, 0);
    WebVttBuilder *generated = youtube_subtitles_builder_create(&budget, 0);
    bool ok = page && generated;
    for (size_t i = 0; ok && i < sizeof(vtt) - 1u; i++)
        ok = webvtt_builder_feed(page, vtt + i, 1u)
            && webvtt_builder_feed(generated, vtt + i, 1u);
    WebVttDocument *authored = webvtt_builder_finish(page);
    WebVttDocument *timed = webvtt_builder_finish(generated);
    size_t a = 0, b = 0;
    ok = ok && webvtt_cue_count(authored) == 3 && webvtt_cue_count(timed) == 3
        && !webvtt_text_at(authored, 3000000, &a)
        && !webvtt_text_at(timed, 3000000, &b)
        && !webvtt_text_at(authored, 1000000, &a);
    const char *text = webvtt_text_at(timed, 1000000, &b);
    ok = ok && text && !strcmp(text, "A");
    webvtt_destroy(timed);
    webvtt_destroy(authored);
    const unsigned char *cues = vtt + sizeof("WEBVTT\n\n") - 1u;
    size_t length = sizeof(vtt) - sizeof("WEBVTT\n\n");
    page = webvtt_builder_create(&budget, 0);
    ok = ok && page && !webvtt_builder_feed(page, cues, length);
    webvtt_builder_destroy(page);
    timed = youtube_subtitles_parse_vtt(&budget, cues, length);
    ok = ok && webvtt_cue_count(timed) == 3;
    webvtt_destroy(timed);
    return ok && budget.current == 0;
}

static bool test_youtube_subtitle_parser(void)
{
    static const unsigned char vtt[] =
        "WEBVTT\n\n"
        "00:00:01.000 --> 00:00:02.400\n"
        "Hello &amp; <b>welcome</b>\n\n"
        "cue-two\n"
        "00:02.800 --> 00:04.000 align:center\n"
        "Second line\ncontinued\n\n"
        "00:05.000 --> 00:06.000\n"
        "After an authored pause\n\n";
    Budget budget;
    budget_init(&budget, 512u * 1024u);
    WebVttDocument *document = youtube_subtitles_parse_vtt(
        &budget, vtt, sizeof(vtt) - 1u);
    size_t cursor = 0;
    bool ok = document != NULL
        && webvtt_cue_count(document) == 3u
        && webvtt_text_at(document, 500000u, &cursor) == NULL;
    const char *first = webvtt_text_at(
        document, UINT64_C(1500000), &cursor);
    const char *second = webvtt_text_at(
        document, UINT64_C(3000000), &cursor);
    ok = ok && first != NULL && strcmp(first, "Hello & welcome") == 0
        && second != NULL && strcmp(second, "Second line continued") == 0;
    cursor = 0;
    const char *gap = webvtt_text_at(
        document, UINT64_C(2700000), &cursor);
    ok = ok && gap != NULL && strcmp(gap, "Hello & welcome") == 0;
    gap = webvtt_text_at(
        document, UINT64_C(4200000), &cursor);
    ok = ok && gap != NULL && strcmp(gap, "Second line continued") == 0;
    gap = webvtt_text_at(
        document, UINT64_C(4700000), &cursor);
    ok = ok && gap != NULL && strcmp(gap, "Second line continued") == 0;
    /* A backwards seek must reset the monotonic lookup cursor. */
    first = webvtt_text_at(
        document, UINT64_C(1500000), &cursor);
    ok = ok && first != NULL && strcmp(first, "Hello & welcome") == 0;
    webvtt_destroy(document);
    if (!ok || budget.current != 0) return false;

    static const unsigned char long_pause_vtt[] =
        "WEBVTT\n\n"
        "00:00:02.000 --> 00:00:03.000\n"
        "Before pause\n\n"
        "00:00:05.000 --> 00:00:06.000\n"
        "After pause\n\n";
    document = youtube_subtitles_parse_vtt(
        &budget, long_pause_vtt, sizeof(long_pause_vtt) - 1u);
    cursor = 0u;
    ok = document != NULL
        && webvtt_text_at(
               document, UINT64_C(3200000), &cursor) == NULL
        && webvtt_text_at(
               document, UINT64_C(4500000), &cursor) == NULL;
    webvtt_destroy(document);
    if (!ok || budget.current != 0) return false;

    /* A current YouTube caption resource can exceed the fixed 256 KiB body
       lane. Feed an oversized synthetic resource across hostile chunk
       boundaries and prove adjacent duplicate cues do not consume the
       retained 2,048-cue bound twice. */
    const size_t source_capacity = 384u * 1024u;
    unsigned char *source = malloc(source_capacity);
    if (source == NULL) return false;
    size_t source_length = 0;
    static const char caption_text[] =
        "A deliberately long caption line that exercises bounded streaming "
        "without retaining the complete wire response.";
    for (unsigned cue = 0; cue < 1000u; cue++) {
        unsigned start = cue;
        unsigned end = cue + 1u;
        for (unsigned duplicate = 0; duplicate < 2u; duplicate++) {
            int written = snprintf(
                (char *) source + source_length,
                source_capacity - source_length,
                "%02u:%02u:%02u.000 --> %02u:%02u:%02u.000\n%s\n\n",
                start / 3600u, start / 60u % 60u, start % 60u,
                end / 3600u, end / 60u % 60u, end % 60u,
                caption_text);
            if (written <= 0
                || (size_t) written >= source_capacity - source_length) {
                free(source);
                return false;
            }
            source_length += (size_t) written;
        }
    }
    Budget streaming_budget;
    budget_init(&streaming_budget, 512u * 1024u);
    WebVttBuilder *builder = youtube_subtitles_builder_create(
        &streaming_budget, 0);
    for (size_t at = 0; builder != NULL && at < source_length;) {
        size_t chunk = source_length - at < 137u
            ? source_length - at : 137u;
        if (!webvtt_builder_feed(builder, source + at, chunk)) {
            webvtt_builder_destroy(builder);
            builder = NULL;
            break;
        }
        at += chunk;
    }
    free(source);
    WebVttDocument *streamed = builder == NULL
        ? NULL : webvtt_builder_finish(builder);
    size_t streamed_cursor = 0;
    const char *late = webvtt_text_at(
        streamed, UINT64_C(999500000), &streamed_cursor);
    ok = streamed != NULL
        && webvtt_cue_count(streamed) == 1000u
        && late != NULL && strcmp(late, caption_text) == 0;
    webvtt_destroy(streamed);
    return ok && streaming_budget.current == 0;
}

static const char *test_youtube_subtitle_single(
    Budget *budget, const char *vtt, WebVttDocument **document)
{
    *document = youtube_subtitles_parse_vtt(
        budget, (const unsigned char *) vtt, strlen(vtt));
    size_t cursor = 0;
    return *document == NULL ? NULL
        : webvtt_text_at(*document, UINT64_C(2000000), &cursor);
}

/* YT-04: caption text is kept whole up to the player's caption buffer, cut
   only on a character boundary, and a long wire line keeps its text. */
static bool test_youtube_subtitle_text_bounds(void)
{
    Budget budget;
    budget_init(&budget, 512u * 1024u);
    static const char zhe[] = "\xd0\x96"; /* U+0416, two bytes */
    char row[256] = {0}, vtt[4096], expected[512];
    for (int i = 0; i < 42; i++) strcat(row, zhe);
    /* Two 42-letter Cyrillic rows and a leading ASCII letter: 170 bytes,
       kept whole. */
    snprintf(vtt, sizeof(vtt),
             "WEBVTT\n\n00:00:01.000 --> 00:00:04.000\nA%s\n%s\n\n",
             row, row);
    snprintf(expected, sizeof(expected), "A%s %s", row, row);
    WebVttDocument *document = NULL;
    const char *text = test_youtube_subtitle_single(&budget, vtt, &document);
    bool ok = text != NULL && strcmp(text, expected) == 0;
    webvtt_destroy(document);
    /* 301 bytes: cut to 255 at a character boundary ("A" and 127 letters). */
    char long_row[512] = "A";
    for (int i = 0; i < 150; i++) strcat(long_row, zhe);
    snprintf(vtt, sizeof(vtt),
             "WEBVTT\n\n00:00:01.000 --> 00:00:04.000\n%s\n\n", long_row);
    text = test_youtube_subtitle_single(&budget, vtt, &document);
    ok = ok && text != NULL && strlen(text) == 255u
        && memcmp(text, long_row, 255u) == 0;
    webvtt_destroy(document);
    /* An auto-caption line whose per-word timing tags make it 600 wire
       bytes keeps all its words; a line of markup alone stays inside the
       cue. */
    size_t used = (size_t) snprintf(vtt, sizeof(vtt),
        "WEBVTT\n\n00:00:01.000 --> 00:00:04.000\n<c></c>\nprevious line\n");
    for (int i = 0; i < 20; i++)
        used += (size_t) snprintf(vtt + used, sizeof(vtt) - used,
            "<00:00:01.%03d><c> word%02d</c>", 100 + i * 10, i);
    if (used < 550u) return false;
    snprintf(vtt + used, sizeof(vtt) - used, "\n\n");
    text = test_youtube_subtitle_single(&budget, vtt, &document);
    ok = ok && text != NULL && strncmp(text, "previous line  word00", 21) == 0
        && strstr(text, "word19") != NULL;
    webvtt_destroy(document);
    /* Visible text longer than the line buffer keeps its first bytes. */
    char wide[1400] = {0};
    for (int i = 0; i < 300; i++) strcat(wide, zhe);
    snprintf(vtt, sizeof(vtt),
             "WEBVTT\n\n00:00:01.000 --> 00:00:04.000\n%s\n\n", wide);
    text = test_youtube_subtitle_single(&budget, vtt, &document);
    ok = ok && text != NULL && strlen(text) == 254u
        && memcmp(text, wide, 254u) == 0;
    webvtt_destroy(document);
    return ok && budget.current == 0;
}

/* YT-11: after the text pool refuses a cue, no later cue is kept, the
   window ends at the last cue before the refusal, and the builder reports
   itself full so the player can stop the transfer. 150-byte cues: 864 fill
   the 32 text blocks; cue 864 is refused, and the short cue 865 after it
   must not be kept either. */
static bool test_youtube_subtitle_truncation_latches(void)
{
    size_t capacity = 512u * 1024u, used = 0;
    char *vtt = malloc(capacity);
    if (vtt == NULL) return false;
    used = (size_t) snprintf(vtt, capacity, "WEBVTT\n\n");
    char text[151];
    memset(text, 'x', 150);
    text[150] = '\0';
    for (unsigned i = 0; i < 867u; i++) {
        unsigned start = i * 4u, end = start + 2u;
        used += (size_t) snprintf(vtt + used, capacity - used,
            "%02u:%02u:%02u.000 --> %02u:%02u:%02u.000\n%s\n\n",
            start / 3600u, start / 60u % 60u, start % 60u,
            end / 3600u, end / 60u % 60u, end % 60u,
            i == 865u ? "ok" : text);
    }
    Budget budget;
    budget_init(&budget, 1024u * 1024u);
    WebVttBuilder *builder =
        youtube_subtitles_builder_create(&budget, 0);
    bool ok = builder != NULL
        && webvtt_builder_feed(
               builder, (const unsigned char *) vtt, used)
        && webvtt_builder_full(builder);
    free(vtt);
    WebVttDocument *document = ok
        ? webvtt_builder_finish(builder) : NULL;
    if (!ok) webvtt_builder_destroy(builder);
    WebVttWindow window = {0};
    size_t cursor = 0;
    ok = ok && document != NULL
        && webvtt_window(document, &window)
        && window.truncated
        && webvtt_cue_count(document) == 864u
        && window.end_us == UINT64_C(3454000000)
        && webvtt_text_at(
               document, UINT64_C(3461000000), &cursor) == NULL;
    webvtt_destroy(document);
    return ok && budget.current == 0;
}

/* One generated cue every 1.5 s, like a long auto-caption track. */
static unsigned char *test_youtube_subtitle_track(unsigned cues,
                                                  size_t *length)
{
    size_t capacity = (size_t) cues * 96u + 16u;
    unsigned char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t used = (size_t) snprintf((char *) source, capacity, "WEBVTT\n\n");
    for (unsigned cue = 0; cue < cues; cue++) {
        unsigned start = cue * 1500u, end = start + 1400u;
        int written = snprintf(
            (char *) source + used, capacity - used,
            "%02u:%02u:%02u.%03u --> %02u:%02u:%02u.%03u\n"
            "word%04u spoken caption text of a long talk\n\n",
            start / 3600000u, start / 60000u % 60u, start / 1000u % 60u,
            start % 1000u, end / 3600000u, end / 60000u % 60u,
            end / 1000u % 60u, end % 1000u, cue);
        if (written <= 0 || (size_t) written >= capacity - used) {
            free(source);
            return NULL;
        }
        used += (size_t) written;
    }
    *length = used;
    return source;
}

static bool test_youtube_subtitle_text_at_cue(
    const WebVttDocument *document, unsigned cue)
{
    char expected[48];
    snprintf(expected, sizeof(expected),
             "word%04u spoken caption text of a long talk", cue);
    size_t cursor = 0;
    const char *text = webvtt_text_at(
        document, (uint64_t) cue * 1500000u + 700000u, &cursor);
    return text != NULL && strcmp(text, expected) == 0;
}

static bool test_youtube_subtitle_windows(void)
{
    WebVttRetry retry = {0};
    const uint64_t end = UINT64_C(3000000000);
    if (!webvtt_retry_extension(&retry, end, 0)
        || webvtt_retry_extension(&retry, end, 0)
        || webvtt_retry_extension(&retry, end, 4999999)
        || !webvtt_retry_extension(&retry, end, 5000000)
        || !webvtt_retry_extension(&retry, end, 10000000)
        || webvtt_retry_extension(&retry, end, 15000000)
        || !webvtt_retry_extension(&retry, end + 1u, 15000000)) return false;
    retry = (WebVttRetry) {0};
    if (!webvtt_retry_extension(&retry, end, UINT64_MAX - 10u)
        || webvtt_retry_extension(&retry, end, UINT64_MAX)
        || webvtt_retry_extension(&retry, end, 0)) return false;
    /* About 88 KiB of caption text spans 22 of the 32 text blocks. Cues in
       blocks 16 and later must not read the text of blocks 0-15. */
    size_t length = 0;
    unsigned char *source = test_youtube_subtitle_track(2000u, &length);
    if (source == NULL) return false;
    Budget budget;
    budget_init(&budget, 1024u * 1024u);
    WebVttDocument *document =
        youtube_subtitles_parse_vtt(&budget, source, length);
    bool ok = document != NULL
        && webvtt_cue_count(document) == 2000u
        && test_youtube_subtitle_text_at_cue(document, 5u)
        && test_youtube_subtitle_text_at_cue(document, 1950u)
        && test_youtube_subtitle_text_at_cue(document, 1999u);
    WebVttWindow window;
    ok = ok && webvtt_window(document, &window)
        && window.start_us == 0 && !window.truncated
        && webvtt_window_action(
               document, UINT64_C(3000000000), UINT64_C(60000000))
               == WEBVTT_WINDOW_KEEP;
    webvtt_destroy(document);
    free(source);
    if (!ok || budget.current != 0) return false;

    /* 3,000 cues exceed the 2,048-cue bound. The document reports where it
       stopped, and asks for a later window only near that point. */
    source = test_youtube_subtitle_track(3000u, &length);
    if (source == NULL) return false;
    document = youtube_subtitles_parse_vtt(&budget, source, length);
    uint64_t last_end_us = UINT64_C(2047) * 1500000u + 1400000u;
    ok = document != NULL
        && webvtt_cue_count(document) == 2048u
        && webvtt_window(document, &window)
        && window.truncated && window.end_us == last_end_us
        && webvtt_window_action(
               document, last_end_us - UINT64_C(61000000),
               UINT64_C(60000000)) == WEBVTT_WINDOW_KEEP
        && webvtt_window_action(
               document, last_end_us - UINT64_C(59000000),
               UINT64_C(60000000)) == WEBVTT_WINDOW_EXTEND
        && webvtt_window_action(
               document, last_end_us + UINT64_C(500000000),
               UINT64_C(60000000)) == WEBVTT_WINDOW_EXTEND;
    webvtt_destroy(document);
    if (!ok || budget.current != 0) {
        free(source);
        return false;
    }

    /* The later window starts at its minimum time and reaches the end of
       the track. A seek back before that minimum asks for a reload. */
    WebVttBuilder *builder = youtube_subtitles_builder_create(
        &budget, UINT64_C(3000000000));
    ok = builder != NULL
        && webvtt_builder_feed(builder, source, length);
    document = ok ? webvtt_builder_finish(builder) : NULL;
    if (!ok) webvtt_builder_destroy(builder);
    free(source);
    ok = document != NULL
        && webvtt_window(document, &window)
        && window.start_us == UINT64_C(3000000000) && !window.truncated
        && test_youtube_subtitle_text_at_cue(document, 2900u)
        && webvtt_window_action(
               document, UINT64_C(3100000000), UINT64_C(60000000))
               == WEBVTT_WINDOW_KEEP
        && webvtt_window_action(
               document, UINT64_C(2980000000), UINT64_C(60000000))
               == WEBVTT_WINDOW_RELOAD;
    webvtt_destroy(document);
    return ok && budget.current == 0;
}

typedef struct {
    size_t calls;
    size_t cancel_at;
} DocumentParseCooperateProbe;

static bool test_document_parse_cooperate(
    void *context, const char *phase, size_t completed_work_units)
{
    DocumentParseCooperateProbe *probe = context;
    /* The statistics walk checkpoints inside the same call; only the feed
       loop's own phase is under test. */
    if (strcmp(phase, "document-parse") != 0 || completed_work_units == 0)
        return true;
    probe->calls++;
    return probe->cancel_at == 0 || probe->calls < probe->cancel_at;
}

static bool test_youtube_lite_commit_cooperates(Budget *budget)
{
    if (budget == NULL) return false;
    size_t entry_baseline = budget->current;
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    /*
     * A search-results page is committed by the site adapter, which hands the
     * whole document to the navigation pump in one piece. The parse of that
     * document is the head of the commit, so it is the one stage during which
     * cancel cannot be sampled and the supervisor cannot paint unless the
     * parse takes checkpoints of its own.
     *
     * The source below is a synthetic response containing the fields the
     * builder reads: twelve videoWithContextRenderer rows whose
     * descriptionSnippet arrives split at the query matches. It is here
     * rather than a hand-sized page because the checkpoint is per window of
     * fed bytes, and a real result page is the smallest document the shipping
     * routes produce that crosses one.
     */
    enum { MANY_SOURCE_CAPACITY = 16384 };
    char *many_source = budget_malloc(budget, MANY_SOURCE_CAPACITY);
    if (many_source == NULL) return false;
    int many_used = snprintf(
        many_source, MANY_SOURCE_CAPACITY,
        "<script>var ytInitialData = '\\x7b\\x22contents\\x22:\\x5b");
    for (size_t i = 0; i < YOUTUBE_LITE_MAXIMUM_RESULTS; i++) {
        int written = snprintf(
            many_source + many_used,
            (size_t) (MANY_SOURCE_CAPACITY - many_used),
            "%s\\x7b\\x22videoWithContextRenderer\\x22:\\x7b"
            "\\x22headline\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x22Animal result %02zu\\x22\\x7d\\x5d\\x7d,"
            "\\x22shortBylineText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x22Nature Channel\\x22\\x7d\\x5d\\x7d,"
            "\\x22lengthText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x223:11\\x22\\x7d\\x5d\\x7d,"
            "\\x22shortViewCountText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x2239M views\\x22\\x7d\\x5d\\x7d,"
            "\\x22publishedTimeText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x222 weeks ago\\x22\\x7d\\x5d\\x7d,"
            "\\x22descriptionSnippet\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
            "\\x22text\\x22:\\x22Welcome to the wild! Watch amazing "
            "\\x22\\x7d,\\x7b\\x22text\\x22:\\x22animal\\x22\\x7d,\\x7b"
            "\\x22text\\x22:\\x22 footage from every continent\\x22\\x7d"
            "\\x5d\\x7d,"
            "\\x22videoId\\x22:\\x22animal_%03zu\\x22\\x7d\\x7d",
            i == 0 ? "" : ",", i, i);
        if (written <= 0 || written >= MANY_SOURCE_CAPACITY - many_used) {
            budget_free(budget, many_source);
            return false;
        }
        many_used += written;
    }
    int many_tail = snprintf(
        many_source + many_used,
            (size_t) (MANY_SOURCE_CAPACITY - many_used),
        "\\x5d\\x7d';</script>");
    if (many_tail <= 0 || many_tail >= MANY_SOURCE_CAPACITY - many_used) {
        budget_free(budget, many_source);
        return false;
    }
    many_used += many_tail;
    if (!youtube_lite_build_document(
            budget, "https://www.youtube.com/results?search_query=animal",
            many_source, (size_t) many_used,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite cooperative search: %s\n", error);
        budget_free(budget, many_source);
        return false;
    }
    budget_free(budget, many_source);
    size_t parse_baseline = budget->current;
    DocumentParseCooperateProbe parse_probe = {0};
    TilefinchPlatformServices parse_services = {
        .context = &parse_probe,
        .cooperate = test_document_parse_cooperate
    };
    tilefinch_platform_set_services(&parse_services);
    PocDocument committed = {0};
    bool parsed = document_parse(
        &committed, budget, document.html, document.html_length, 512);
    document_destroy(&committed);
    DocumentParseCooperateProbe cancel_probe = {.cancel_at = 1};
    parse_services.context = &cancel_probe;
    tilefinch_platform_set_services(&parse_services);
    PocDocument abandoned = {0};
    bool cancelled = !document_parse(
        &abandoned, budget, document.html, document.html_length, 512);
    document_destroy(&abandoned);
    tilefinch_platform_set_services(NULL);
    bool cooperative_commit_ok =
        document.result_count == YOUTUBE_LITE_MAXIMUM_RESULTS
        /* The checkpoint is only owed once a document crosses a window; a
           fixture that stopped crossing one would pass silently. */
        && document.html_length > 8u * 1024u
        && parsed && parse_probe.calls >= 1
        && cancelled && cancel_probe.calls == 1
        && budget->current == parse_baseline;
    if (!cooperative_commit_ok) {
        fprintf(stderr,
                "youtube lite cooperative commit: results=%zu html=%zu "
                "parsed=%d calls=%zu cancelled=%d cancel-calls=%zu "
                "retained=%zu/%zu\n",
                document.result_count, document.html_length, (int) parsed,
                parse_probe.calls, (int) cancelled, cancel_probe.calls,
                budget->current, parse_baseline);
    }
    youtube_lite_document_destroy(&document);
    return cooperative_commit_ok && budget->current == entry_baseline;
}

static int test_youtube_portrait_renditions(void)
{
    static const char response[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},"
        "\"videoDetails\":{\"title\":\"Portrait fixture\"},"
        "\"streamingData\":{\"formats\":["
        "{\"itag\":18,\"width\":240,\"height\":426,\"contentLength\":\"2000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/tall240.mp4\"},"
        "{\"itag\":22,\"width\":360,\"height\":640,\"contentLength\":\"3000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/tall360.mp4\"}]}}";
    YoutubeStream stream;
    char error[256];
    CHECK(youtube_parse_player_response(response, sizeof(response) - 1u,
                                       "TFTEST00001", 240, &stream,
                                       error, sizeof(error)));
    CHECK(stream.width == 240 && stream.height == 426);
    CHECK(strcmp(stream.media_url, "https://rr1.googlevideo.com/tall240.mp4") == 0);
    CHECK(youtube_parse_player_response(response, sizeof(response) - 1u,
                                       "TFTEST00001", 360, &stream,
                                       error, sizeof(error)));
    CHECK(stream.width == 240 && stream.height == 426);
    CHECK(!youtube_parse_player_response(response, sizeof(response) - 1u,
                                        "TFTEST00001", 144, &stream,
                                        error, sizeof(error)));
    /* Adaptive/progressive ranking must use the same short-side quality.
       A taller 240p picture must not outrank a landscape 360p rendition. */
    static const char mixed[] =
        "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
        "\"formats\":[{\"width\":240,\"height\":426,\"contentLength\":\"2000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/tall240.mp4\"}],"
        "\"adaptiveFormats\":[{\"width\":640,\"height\":360,\"contentLength\":\"3000\","
        "\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401e\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/wide360.mp4\"},"
        "{\"contentLength\":\"1000\",\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com/audio.m4a\"}]}}";
    CHECK(youtube_parse_player_response(mixed, sizeof(mixed) - 1u,
        "TFTEST00001", 360, &stream, error, sizeof(error)));
    CHECK(stream.width == 640 && stream.height == 360);
    return 0;
}

#include "youtube_channel_pages.inc"

static int test_youtube_lite_lockup_cards(void)
{
    /* Synthetic provider data, not a retained third-party response. A card
       must identify itself as a video; nested endpoints cannot supply its ID
       or overwrite metadata. Both formats preserve response order. */
    static const char source[] =
        "<script>var ytInitialData = '{\"contents\":["
        "{\"lockupViewModel\":{\"contentType\":\"LOCKUP_CONTENT_TYPE_PLAYLIST\","
        "\"contentId\":\"NOTVIDEO001\"}},"
        "{\"videoRenderer\":{\"videoId\":\"LEGACY00001\","
        "\"title\":{\"simpleText\":\"Legacy first\"}}},"
        "{\"lockupViewModel\":{\"endpoint\":{\"contentId\":\"WRONG000001\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\"},"
        "\"contentId\":\"LOCKUP00001\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
        "\"contentImage\":{\"thumbnailViewModel\":{\"overlays\":["
        "{\"thumbnailBadgeViewModel\":{\"text\":\"HD\"}},{"
        "\"thumbnailBadgeViewModel\":{\"text\":\"4:12\"}}]}},"
        "\"metadata\":{\"lockupMetadataViewModel\":{"
        "\"title\":{\"content\":\"New & clear\"},\"metadata\":{"
        "\"contentMetadataViewModel\":{\"metadataRows\":["
        "{\"metadataParts\":[{\"text\":{\"content\":\"Example channel\"}}]},"
        "{\"metadataParts\":[{\"text\":{\"content\":\"20K views\"}},"
        "{\"text\":{\"content\":\"3 days ago\"}}]},"
        "{\"metadataParts\":[{\"text\":{\"content\":\"A short <description>\"}}]}"
        "]}}}}}},"
        "{\"lockupViewModel\":{\"contentId\":\"LEGACY00001\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\"}},"
        "{\"lockupViewModel\":{\"endpoint\":{\"contentId\":\"NESTED00001\"},"
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\"}},"
        "{\"lockupViewModel\":{\"contentId\":\"INVALID/id\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\"}},"
        "{\"lockupViewModel\":{\"contentId\":\"LOCKUP00002\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\"}}"
        "]}';</script>";
    Budget budget;
    budget_init(&budget, 2 * MIB);
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    CHECK(youtube_lite_build_document(
        &budget, "https://www.youtube.com/results?search_query=fixture",
        source, sizeof(source) - 1u, &document, error, sizeof(error)));
    CHECK(document.result_count == 3u);
    const char *legacy = strstr(document.html, "Legacy first");
    const char *lockup = strstr(document.html, "New &amp; clear");
    CHECK(legacy != NULL && lockup != NULL && legacy < lockup);
    CHECK(strstr(document.html, "Example channel") != NULL);
    CHECK(strstr(document.html, "20K views") != NULL);
    CHECK(strstr(document.html, "3 days ago") != NULL);
    CHECK(strstr(document.html, "4:12") != NULL);
    CHECK(strstr(document.html, "A short &lt;description&gt;") != NULL);
    CHECK(strstr(document.html, "watch?v=LOCKUP00002") != NULL);
    CHECK(strstr(document.html, "NOTVIDEO001") == NULL);
    CHECK(strstr(document.html, "WRONG000001") == NULL);
    CHECK(strstr(document.html, "NESTED00001") == NULL);
    youtube_lite_document_destroy(&document);
    CHECK(budget.current == 0);
    return 0;
}

/* Synthetic provider data. A live card shows the provider's LIVE label in
   place of a length and keeps its "watching" count; a scheduled card shows
   its own label and "Scheduled for" text and opens its page instead of the
   player. Each provider shape is covered: the time-status overlay, the
   desktop LIVE NOW badge, the lockup's live badge, and upcomingEventData
   without an overlay. */
static int test_youtube_lite_broadcast_cards(void)
{
    static const char source[] =
        "<script>var ytInitialData = '{\"contents\":["
        "{\"videoWithContextRenderer\":{\"videoId\":\"LIVENOW0001\","
        "\"headline\":{\"runs\":[{\"text\":\"Newsroom\"}]},"
        "\"shortViewCountText\":{\"runs\":[{\"text\":\"10K\"},"
        "{\"text\":\" watching\"}]},"
        "\"thumbnailOverlays\":[{\"thumbnailOverlayTimeStatusRenderer\":{"
        "\"text\":{\"runs\":[{\"text\":\"EN DIRECT\"}]},\"style\":\"LIVE\"}}]}},"
        "{\"compactVideoRenderer\":{\"videoId\":\"UPCOMING001\","
        "\"title\":{\"runs\":[{\"text\":\"Launch\"}]},"
        "\"shortViewCountText\":{\"runs\":[{\"text\":\"17\"},"
        "{\"text\":\" waiting\"}]},"
        "\"upcomingEventData\":{\"startTime\":\"1793269800\","
        "\"upcomingEventText\":{\"runs\":[{\"text\":\"Scheduled for \"},"
        "{\"text\":\"10/29/26, 10:30 AM\"}]}},"
        "\"thumbnailOverlays\":[{\"thumbnailOverlayTimeStatusRenderer\":{"
        "\"text\":{\"runs\":[{\"text\":\"Upcoming\"}]},\"style\":\"UPCOMING\"}}]}},"
        "{\"videoRenderer\":{\"videoId\":\"LIVEBADGE01\","
        "\"title\":{\"simpleText\":\"Desktop live\"},"
        "\"badges\":[{\"metadataBadgeRenderer\":{\"style\":\"BADGE_STYLE_TYPE_NEW\","
        "\"label\":\"New\"}},{\"metadataBadgeRenderer\":{"
        "\"style\":\"BADGE_STYLE_TYPE_LIVE_NOW\",\"label\":\"LIVE\"}}]}},"
        "{\"lockupViewModel\":{\"contentId\":\"LOCKLIVE001\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
        "\"contentImage\":{\"thumbnailViewModel\":{\"overlays\":["
        "{\"thumbnailBottomOverlayViewModel\":{\"badges\":["
        "{\"thumbnailBadgeViewModel\":{\"text\":\"LIVE\","
        "\"badgeStyle\":\"THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE\"}}]}}]}},"
        "\"metadata\":{\"lockupMetadataViewModel\":{"
        "\"title\":{\"content\":\"Marble run\"}}}}},"
        "{\"videoWithContextRenderer\":{\"videoId\":\"SCHEDULED01\","
        "\"headline\":{\"runs\":[{\"text\":\"Premiere\"}]},"
        "\"upcomingEventData\":{\"startTime\":\"1793269800\"}}},"
        "{\"videoWithContextRenderer\":{\"videoId\":\"ORDINARY001\","
        "\"headline\":{\"runs\":[{\"text\":\"Ordinary\"}]},"
        "\"lengthText\":{\"runs\":[{\"text\":\"4:12\"}]},"
        "\"shortViewCountText\":{\"runs\":[{\"text\":\"20K views\"}]},"
        "\"thumbnailOverlays\":[{\"thumbnailOverlayTimeStatusRenderer\":{"
        "\"text\":{\"runs\":[{\"text\":\"4:12\"}]},\"style\":\"DEFAULT\"}}]}}"
        "]}';</script>";
    Budget budget;
    budget_init(&budget, 2 * MIB);
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    CHECK(youtube_lite_build_document(
        &budget, "https://www.youtube.com/results?search_query=fixture",
        source, sizeof(source) - 1u, &document, error, sizeof(error)));
    CHECK(document.result_count == 6u);
    const char *html = document.html;
    /* The card of one video ID: its row up to the next row. */
    #define BROADCAST_CARD(id) strstr(html, "watch?v=" id "\"")
    const char *live = BROADCAST_CARD("LIVENOW0001");
    const char *upcoming = BROADCAST_CARD("UPCOMING001");
    const char *badge = BROADCAST_CARD("LIVEBADGE01");
    const char *lockup = BROADCAST_CARD("LOCKLIVE001");
    const char *scheduled = BROADCAST_CARD("SCHEDULED01");
    const char *ordinary = BROADCAST_CARD("ORDINARY001");
    #undef BROADCAST_CARD
    CHECK(live != NULL && upcoming != NULL && badge != NULL
          && lockup != NULL && scheduled != NULL && ordinary != NULL);
    CHECK(live < upcoming && upcoming < badge && badge < lockup
          && lockup < scheduled && scheduled < ordinary);
    const char *live_label = strstr(
        live, "<span class=\"duration live\">EN DIRECT</span>");
    CHECK(live_label != NULL && live_label < upcoming);
    const char *watching = strstr(live, "10K watching");
    CHECK(watching != NULL && watching < upcoming);
    const char *waiting = strstr(upcoming, "17 waiting");
    CHECK(waiting != NULL && waiting < badge);
    const char *upcoming_label = strstr(
        upcoming, "<span class=duration>Upcoming</span>");
    CHECK(upcoming_label != NULL && upcoming_label < badge);
    const char *when = strstr(upcoming, "Scheduled for 10/29/26, 10:30 AM");
    CHECK(when != NULL && when < badge);
    const char *badge_label = strstr(
        badge, "<span class=\"duration live\">LIVE</span>");
    CHECK(badge_label != NULL && badge_label < lockup);
    const char *lockup_label = strstr(
        lockup, "<span class=\"duration live\">LIVE</span>");
    CHECK(lockup_label != NULL && lockup_label < scheduled);
    CHECK(strstr(html, "<span class=duration>4:12</span>") != NULL);
    CHECK(strstr(html, "duration live\">4:12") == NULL);
    /* Every card but the two scheduled ones opens the player. */
    CHECK(strstr(html, "data-tilefinch-provider-media href=\""
                       "https://www.youtube.com/watch?v=LIVENOW0001") != NULL);
    CHECK(strstr(html, "data-tilefinch-provider-media href=\""
                       "https://www.youtube.com/watch?v=LOCKLIVE001") != NULL);
    CHECK(strstr(html, "data-tilefinch-provider-media href=\""
                       "https://www.youtube.com/watch?v=ORDINARY001") != NULL);
    CHECK(strstr(html, "<a class=card href=\""
                       "https://www.youtube.com/watch?v=UPCOMING001") != NULL);
    CHECK(strstr(html, "<a class=card href=\""
                       "https://www.youtube.com/watch?v=SCHEDULED01") != NULL);
    youtube_lite_document_destroy(&document);
    /* A live broadcast's watch page reports a length of 0; it shows none. */
    static const char live_watch[] =
        "<script>var ytInitialPlayerResponse = {"
        "\"videoDetails\":{\"videoId\":\"LIVENOW0001\","
        "\"title\":\"Newsroom\",\"author\":\"Fixture channel\","
        "\"lengthSeconds\":\"0\",\"isLive\":true,"
        "\"isLiveContent\":true}};</script>";
    CHECK(youtube_lite_build_document(
        &budget, "https://www.youtube.com/watch?v=LIVENOW0001",
        live_watch, sizeof(live_watch) - 1u, &document,
        error, sizeof(error)));
    CHECK(strstr(document.html, "Newsroom") != NULL
          && strstr(document.html, "0:00") == NULL);
    youtube_lite_document_destroy(&document);
    /* Up next suggestions go through the same classifier and badge. */
    static const char up_next[] =
        "<script>var ytInitialData='{\"contents\":["
        "{\"compactVideoRenderer\":{\"videoId\":\"NEXTLIVE001\","
        "\"title\":{\"simpleText\":\"Next live\"},"
        "\"thumbnailOverlays\":[{\"thumbnailOverlayTimeStatusRenderer\":{"
        "\"text\":{\"runs\":[{\"text\":\"LIVE\"}]},\"style\":\"LIVE\"}}]}},"
        "{\"lockupViewModel\":{\"contentId\":\"NEXTLOCK001\","
        "\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
        "\"contentImage\":{\"thumbnailViewModel\":{\"overlays\":["
        "{\"thumbnailBottomOverlayViewModel\":{\"badges\":["
        "{\"thumbnailBadgeViewModel\":{\"text\":\"LIVE\","
        "\"badgeStyle\":\"THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE\"}}]}}]}},"
        "\"metadata\":{\"lockupMetadataViewModel\":{"
        "\"title\":{\"content\":\"Next lockup\"}}}}}"
        "]}';</script>"
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{"
        "\"videoId\":\"TFTEST00001\",\"title\":\"Watch fixture\","
        "\"lengthSeconds\":\"200\"}};</script>";
    CHECK(youtube_lite_build_document(
        &budget,
        "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=details",
        up_next, sizeof(up_next) - 1u, &document, error, sizeof(error)));
    const char *next_heading = strstr(document.html, "<h2>Up next</h2>");
    const char *next_live = strstr(document.html, "watch?v=NEXTLIVE001\"");
    const char *next_lockup = strstr(document.html, "watch?v=NEXTLOCK001\"");
    CHECK(next_heading != NULL && next_live != NULL && next_lockup != NULL
          && next_heading < next_live && next_live < next_lockup);
    const char *next_badge = strstr(
        next_live, "<span class=\"duration live\">LIVE</span>");
    CHECK(next_badge != NULL && next_badge < next_lockup);
    CHECK(strstr(next_lockup, "<span class=\"duration live\">LIVE</span>")
          != NULL);
    youtube_lite_document_destroy(&document);
    CHECK(budget.current == 0);
    return 0;
}

/* A result title longer than its two lines ends in an ellipsis rather than
   stopping mid-word, and a title that fits stays exactly as it was. */
static int test_youtube_lite_long_title_is_marked(Budget *layout_budget)
{
    static char source[1024];
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    char title[300];
    size_t used = 0;
    while (used + 8u < sizeof(title)) {
        memcpy(title + used, "longish ", 8u);
        used += 8u;
    }
    title[used] = '\0';
    int length = snprintf(source, sizeof(source),
        "<!doctype html><script>var ytInitialData = '"
        "\\x7b\\x22contents\\x22:\\x5b\\x7b\\x22videoRenderer\\x22:\\x7b"
        "\\x22title\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b\\x22text\\x22:\\x22%s\\x22\\x7d\\x5d\\x7d,"
        "\\x22videoId\\x22:\\x22abc_DEF-123\\x22\\x7d\\x7d\\x5d\\x7d';</script>", title);
    CHECK(length > 0 && (size_t) length < sizeof(source));
    YoutubeLiteDocument document = {0};
    char error[128] = {0};
    CHECK(youtube_lite_build_document(
        &budget, "https://www.youtube.com/results?search_query=psp",
        source, (size_t) length, &document, error, sizeof(error)));
    PocDocument parsed = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&parsed, layout_budget, document.html,
                         document.html_length, 17)
          && stylesheet_build(&sheet, layout_budget, &parsed, 480)
          && layout_build(&layout, layout_budget, &parsed, &sheet, NULL, NULL, 480));
    bool marked = false;
    for (size_t at = 0; at < layout.count; at++) {
        const DrawCommand *command = &layout.commands[at];
        if (command->type != DRAW_TEXT) continue;
        for (size_t byte = 0; byte + 3u <= command->text_length; byte++)
            marked = marked
                || memcmp(command->text + byte, "\xe2\x80\xa6", 3u) == 0;
    }
    CHECK(marked);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&parsed);
    youtube_lite_document_destroy(&document);
    CHECK(budget.current == 0);
    return 0;
}

static bool test_youtube_lite_document_builder(Budget *layout_budget)
{
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY] = {0};
    if (youtube_lite_route("https://www.youtube.com/")
            != YOUTUBE_LITE_ROUTE_HOME
        || youtube_lite_route(
               "https://m.youtube.com/results?search_query=psp")
            != YOUTUBE_LITE_ROUTE_SEARCH
        || youtube_lite_route(
               "https://youtu.be/TFTEST00001?t=3")
            != YOUTUBE_LITE_ROUTE_WATCH
        || youtube_lite_route(
               "https://www.youtube.com/watch?v=TFTEST00001"
               "&tilefinch_view=comments")
            != YOUTUBE_LITE_ROUTE_WATCH
        || youtube_lite_route("https://www.youtube.com/@fixturechannel")
            != YOUTUBE_LITE_ROUTE_CHANNEL
        || youtube_watch_url_supported(
               "https://www.youtube.com/watch?v=TFTEST00001"
               "&tilefinch_view=comments")
        || youtube_watch_url_supported(
               "https://www.youtube.com/watch?v=TFTEST00001"
               "&tilefinch_view=description")
        || youtube_lite_route("http://www.youtube.com/")
            != YOUTUBE_LITE_ROUTE_HOME
        || youtube_lite_route("https://notyoutube.com/")
            != YOUTUBE_LITE_ROUTE_NONE
        || youtube_lite_route("https://www.youtube.com/shorts/TFTEST00001")
            != YOUTUBE_LITE_ROUTE_WATCH
        || !youtube_watch_url_video_id(
               "https://m.youtube.com/shorts/TFTEST00001?feature=share", video_id)
        || strcmp(video_id, "TFTEST00001") != 0
        || youtube_watch_url_video_id(
               "https://www.youtube.com/shorts/TFTEST00001/extra", video_id)
        || youtube_watch_url_video_id(NULL, video_id)
        || youtube_watch_url_video_id(
               "https://youtu.be/TFTEST00001", NULL)
        || !youtube_watch_url_video_id(
               "https://www.youtube.com/watch?v=TFTEST00001&list=x",
               video_id)
        || strcmp(video_id, "TFTEST00001") != 0
        || youtube_watch_url_video_id(
               "https://www.youtube.com/results?search_query=test&v=TFTEST00001",
               video_id)
        || youtube_lite_route(
               "https://www.youtube.com/results?search_query=test&v=TFTEST00001")
            != YOUTUBE_LITE_ROUTE_SEARCH
        || youtube_watch_url_video_id(
               "https://www.youtube.com/signin?v=TFTEST00001&next=%2F",
               video_id)
        || youtube_lite_route(
               "https://www.youtube.com/signin?v=TFTEST00001&next=%2F")
            != YOUTUBE_LITE_ROUTE_HOME
        || youtube_watch_url_video_id(
               "https://www.youtube.com:8443/watch?v=TFTEST00001",
               video_id)
        || youtube_lite_route(
               "https://www.youtube.com:8443/watch?v=TFTEST00001")
            != YOUTUBE_LITE_ROUTE_NONE
        || youtube_lite_signin_handoff_url(
               "https://www.youtube.com:8443/signin?next=%2F")) return false;

    static const char search_source[] =
        "<!doctype html><script>var ytInitialData = '"
        "\\x7b\\x22contents\\x22:\\x5b"
        "\\x7b\\x22videoWithContextRenderer\\x22:\\x7b"
        "\\x22headline\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x22PSP & Guide\\x22\\x7d\\x5d\\x7d,"
        "\\x22shortBylineText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x22Channel One\\x22\\x7d\\x5d\\x7d,"
        "\\x22lengthText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x223:14\\x22\\x7d\\x5d\\x7d,"
        "\\x22shortViewCountText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x2212K views\\x22\\x7d\\x5d\\x7d,"
        "\\x22publishedTimeText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x222 days ago\\x22\\x7d\\x5d\\x7d,"
        /* The mobile page splits a description snippet across runs at every
           query match. */
        "\\x22descriptionSnippet\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x22Hands-on with the \\x22\\x7d,\\x7b"
        "\\x22text\\x22:\\x22PSP\\x22\\x7d,\\x7b"
        "\\x22text\\x22:\\x22 & homebrew\\x22\\x7d\\x5d\\x7d,"
        "\\x22videoId\\x22:\\x22abc_DEF-123\\x22\\x7d\\x7d,"
        "\\x7b\\x22videoRenderer\\x22:\\x7b"
        "\\x22title\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x22Second Video\\x22\\x7d\\x5d\\x7d,"
        /* The desktop shape wraps the same text one level deeper. */
        "\\x22detailedMetadataSnippets\\x22:\\x5b\\x7b"
        "\\x22snippetText\\x22:\\x7b\\x22runs\\x22:\\x5b\\x7b"
        "\\x22text\\x22:\\x22Desktop snippet shape\\x22\\x7d\\x5d\\x7d\\x7d"
        "\\x5d,"
        "\\x22videoId\\x22:\\x22zyx_987-ABC\\x22\\x7d\\x7d"
        "\\x5d\\x7d';</script>";

    Budget budget;
    budget_init(&budget, 2 * MIB);
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    if (!youtube_lite_build_document(
            &budget, "https://www.youtube.com/",
            search_source, sizeof(search_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite home: %s\n", error);
        return false;
    }
    bool home_ok =
        document.route == YOUTUBE_LITE_ROUTE_HOME
        && strstr(document.html, "public mobile-page data") == NULL
        && strstr(document.html, "Lightweight view") == NULL
        && strstr(document.html, "Suggestions will load") == NULL
        && strstr(document.html, "Refresh suggestions") == NULL
        && strstr(document.html, "id=yt-feed-status") == NULL
        && strstr(
               document.html,
               "id=yt-search name=search_query type=search dir=auto "
               "aria-label=\"Search YouTube\" "
               "placeholder=\"Search YouTube\" value=\"\" autofocus")
               != NULL;
    youtube_lite_document_destroy(&document);
    if (!home_ok || budget.current != 0) return false;

    if (!youtube_lite_build_document(
            &budget,
            "https://www.youtube.com/results?"
            "search_query=PSP+%26+homebrew",
            search_source, sizeof(search_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite search: %s\n", error);
        return false;
    }
    bool search_ok =
        document.route == YOUTUBE_LITE_ROUTE_SEARCH
        && document.result_count == 2
        && document.source_bytes == sizeof(search_source) - 1
        && document.html != NULL && document.html_length != 0
        && strstr(document.html, "name=search_query") != NULL
        && strstr(document.html, "<a class=card autofocus") != NULL
        && strstr(document.html, "data-tilefinch-provider-media") != NULL
        /* Play is a native action and only needs the canonical video ID.
           Keeping the (potentially 3x-encoded) search query belongs to the
           Details link, where it restores the search form on the watch page. */
        && strstr(document.html,
                  "data-tilefinch-provider-media href=\""
                  "https://www.youtube.com/watch?v=abc_DEF-123\" aria-label=\"Play\" id=yt-result-card-abc_DEF-123>")
               != NULL
        && strstr(document.html,
                  "class=details href=\"https://www.youtube.com/watch?v=")
               != NULL
        && strstr(document.html,
                  "<span class=details-icon aria-hidden=true>"
                  "<span class=details-i-dot></span>") != NULL
        && strstr(document.html,
                  "<span class=details-i-stem></span></span></a></div>")
               != NULL
        && strstr(document.html, "class=compact-results") == NULL
        && strstr(document.html, "view-switch") == NULL
        && strstr(document.html, "tilefinch_layout") == NULL
        && strstr(document.html, "value=\"PSP &amp; homebrew\" autofocus")
               == NULL
        && strstr(document.html, "PSP &amp; homebrew") != NULL
        && strstr(document.html, "PSP &amp; Guide") != NULL
        && strstr(document.html,
                  "watch?v=abc_DEF-123&amp;search_query="
                  "PSP%20%26%20homebrew") != NULL
        && strstr(document.html,
                  "i.ytimg.com/vi/abc_DEF-123/mqdefault.jpg") != NULL
        && strstr(document.html,
                  "width=160 height=90 loading=lazy alt=\"\"") != NULL
        && strstr(document.html, "Channel One") != NULL
        && strstr(document.html, "<span class=\"meta channel\">Channel One</span>")
               != NULL
        && strstr(document.html, "<a class=channel") == NULL
        && strstr(document.html, "Second Video") != NULL
        /* A result row carries its description under the title, styled as a
           single clipped line so the row cannot grow without bound. */
        && strstr(document.html,
                  ".snippet{display:block;font-size:11px") != NULL
        && strstr(document.html,
                  "white-space:nowrap;overflow:clip;"
                  "text-overflow:ellipsis}") != NULL
        && strstr(document.html,
                  "<span class=snippet>Hands-on with the PSP "
                  "&amp; homebrew</span>") != NULL
        && strstr(document.html,
                  "<span class=snippet>Desktop snippet shape</span>")
               != NULL
        && strstr(document.html, "<span class=snippet></span>") == NULL
        && strstr(document.html, "<script") == NULL;
    youtube_lite_document_destroy(&document);
    if (!search_ok || budget.current != 0) return false;

    if (!youtube_lite_build_document(
            &budget,
            "https://www.youtube.com/results?"
            "search_query=PSP+%26+homebrew&tilefinch_layout=compact",
            search_source, sizeof(search_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite compact search: %s\n", error);
        return false;
    }
    bool compact_body =
        strstr(document.html, "<body class=compact-results>") != NULL;
    bool compact_has_no_page_switch =
        strstr(document.html, "view-switch") == NULL
        && strstr(document.html, "tilefinch_layout") == NULL;
    bool compact_card_css = strstr(document.html,
                  ".compact-results .result-row{min-height:60px;"
                  "margin-bottom:3px;gap:6px}"
                  ".compact-results .card{min-height:60px;padding:2px 4px;gap:8px;align-items:center}")
               != NULL;
    bool compact_thumb_css = strstr(document.html,
                  ".compact-results .thumb-wrap{width:106px;height:60px}")
               != NULL
        /* A 106x60 box needs no more than YouTube's smallest picture. */
        && strstr(document.html, "i.ytimg.com/vi/abc_DEF-123/default.jpg\"") != NULL
        && strstr(document.html, "mqdefault") == NULL;
    bool compact_hide_css = strstr(document.html,
                  ".compact-results .snippet{display:none}") != NULL;
    bool compact_duration_overlay = strstr(document.html,
                  "<span class=duration>3:14</span>") != NULL
        && strstr(document.html,
                  ".duration{position:absolute;right:5px;bottom:4px;")
               != NULL;
    bool compact_search_ok =
        document.route == YOUTUBE_LITE_ROUTE_SEARCH
        && document.result_count == 2 && compact_body
        && compact_has_no_page_switch && compact_card_css && compact_thumb_css
        && compact_hide_css && compact_duration_overlay
        && strstr(document.html, "<a class=card autofocus") != NULL
        && strstr(document.html,
                  "flex:none;width:40px;height:38px;")
               != NULL;
    if (!compact_search_ok) {
        fprintf(stderr, "youtube compact markup: body=%d no-switch=%d "
                "card=%d thumb=%d hide=%d duration=%d\n",
                compact_body, compact_has_no_page_switch,
                compact_card_css, compact_thumb_css, compact_hide_css,
                compact_duration_overlay);
    }
    PocDocument compact_document = {0};
    Stylesheet compact_sheet = {0};
    LayoutDocument compact_layout = {0};
    bool compact_parsed = compact_search_ok && document_parse(
        &compact_document, layout_budget, document.html,
        document.html_length, 17);
    bool compact_styled = compact_parsed && stylesheet_build(
        &compact_sheet, layout_budget, &compact_document, 480);
    bool compact_laid_out = compact_styled && layout_build(
        &compact_layout, layout_budget, &compact_document,
        &compact_sheet, NULL, NULL, 480);
    compact_search_ok = compact_search_ok && compact_parsed
        && compact_styled && compact_laid_out;
    const LinkRegion *compact_first = NULL;
    const LinkRegion *compact_second = NULL;
    static const char watch_prefix[] =
        "https://www.youtube.com/watch?v=";
    for (size_t i = 0; compact_search_ok
         && i < compact_layout.link_count; i++) {
        const LinkRegion *link = &compact_layout.links[i];
        if (link->url_length < sizeof(watch_prefix) - 1u
            || memcmp(link->url, watch_prefix,
                      sizeof(watch_prefix) - 1u) != 0) continue;
        if (compact_first == NULL) compact_first = link;
        /* The centered details button has the same destination prefix
           but a different top edge within the first row. */
        else if (link->y >= compact_first->y + compact_first->height) {
            compact_second = link;
            break;
        }
    }
    compact_search_ok = compact_search_ok
        && compact_first != NULL && compact_second != NULL
        && compact_first->height <= 64
        && compact_second->y - compact_first->y <= 68;
    if (!compact_search_ok) {
        fprintf(
            stderr,
            "youtube compact layout: links=%zu first=%p second=%p "
            "first-y=%d first-h=%d second-y=%d parse=%d style=%d layout=%d\n",
            compact_layout.link_count, (void *) compact_first,
            (void *) compact_second,
            compact_first == NULL ? -1 : compact_first->y,
            compact_first == NULL ? -1 : compact_first->height,
            compact_second == NULL ? -1 : compact_second->y,
            compact_parsed, compact_styled, compact_laid_out);
    } else {
        printf("youtube compact layout: first-y=%d height=%d step=%d\n",
               compact_first->y, compact_first->height,
               compact_second->y - compact_first->y);
    }
    layout_destroy(&compact_layout);
    stylesheet_destroy(&compact_sheet);
    document_destroy(&compact_document);
    youtube_lite_document_destroy(&document);
    if (!compact_search_ok || budget.current != 0) return false;

    /*
     * The snippet runs well past the 96 byte visible budget and places a
     * two-byte character across the cut, so the clamp has to fall back to the
     * preceding boundary rather than emit half a sequence.
     */
    static const char continuation_source[] =
        "{\"onResponseReceivedCommands\":[{\"appendContinuationItemsAction\":"
        "{\"continuationItems\":[{\"videoRenderer\":{"
        "\"title\":{\"runs\":[{\"text\":\"Third Video\"}]},"
        "\"descriptionSnippet\":{\"runs\":[{\"text\":"
        "\"Bounded snippets never copy an unbounded description, "
        "so this one runs far past the row budgets"
        "\xc3\xbc" "ber alles and onwards\"}]},"
        "\"videoId\":\"third_1234\"}},{\"continuationItemRenderer\":{"
        "\"continuationEndpoint\":{\"continuationCommand\":{"
        "\"token\":\"NEXT+/=\"}}}}]}}]}";
    if (!youtube_lite_build_document_with_comments(
            &budget,
            "https://www.youtube.com/results?search_query=PSP"
            "&tilefinch_token=FIRST",
            search_source, sizeof(search_source) - 1,
            continuation_source, sizeof(continuation_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite search continuation: %s\n", error);
        return false;
    }
    bool continuation_ok =
        document.result_count == 1
        && strstr(document.html, "Third Video") != NULL
        && strstr(document.html, "<a class=card autofocus") != NULL
        && strstr(document.html, "Load more results") != NULL
        && strstr(document.html, "NEXT%2B%2F%3D") != NULL
        && strstr(document.html,
                  "<span class=snippet>Bounded snippets never copy an "
                  "unbounded description, so this one runs far past the "
                  "row budgets" "\xe2\x80\xa6" "</span>") != NULL
        && strstr(document.html, "\xc3\xbc") == NULL
        && strstr(document.html, "ber alles") == NULL
        && strstr(document.html, "PSP &amp; Guide") == NULL;
    youtube_lite_document_destroy(&document);
    if (!continuation_ok || budget.current != 0) return false;

    if (!youtube_lite_build_document_with_comments(
            &budget,
            "https://www.youtube.com/results?search_query=PSP"
            "&tilefinch_layout=compact&tilefinch_token=FIRST",
            search_source, sizeof(search_source) - 1,
            continuation_source, sizeof(continuation_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite compact continuation: %s\n", error);
        return false;
    }
    bool compact_continuation_ok =
        document.result_count == 1
        && strstr(document.html, "<body class=compact-results>") != NULL
        && strstr(document.html,
                  "results?search_query=PSP&amp;"
                  "tilefinch_token=NEXT%2B%2F%3D") != NULL
        && strstr(document.html, "tilefinch_layout") == NULL;
    youtube_lite_document_destroy(&document);
    if (!compact_continuation_ok || budget.current != 0) return false;

    if (!youtube_lite_build_document(
            &budget, "https://www.youtube.com/@fixturechannel",
            search_source, sizeof(search_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite channel: %s\n", error);
        return false;
    }
    bool channel_ok =
        document.route == YOUTUBE_LITE_ROUTE_CHANNEL
        && strstr(document.html, "<nav class=channel-tabs>") != NULL
        && strstr(document.html, "PSP &amp; Guide") != NULL;
    youtube_lite_document_destroy(&document);
    if (!channel_ok || budget.current != 0) return false;

    static const char watch_source[] =
        "<script>var ytInitialPlayerResponse = null;</script>"
        "<script>var ytInitialPlayerResponse = {"
        "\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Fixture \\u0076ideo & friends\","
        "\"author\":\"Fixture channel\",\"lengthSeconds\":\"19\","
        "\"viewCount\":\"350000000\","
        "\"shortDescription\":\"The first line.\\nSecond <line>.\"},"
        "\"microformat\":{\"playerMicroformatRenderer\":{"
        "\"publishDate\":\"2005-04-23\",\"category\":\"People & Blogs\""
        "}}};</script>";
    if (!youtube_lite_build_document(
            &budget,
            "https://www.youtube.com/watch?v=TFTEST00001"
            "&search_query=PSP+%26+homebrew",
            watch_source, sizeof(watch_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite watch: %s\n", error);
        return false;
    }
    const char *hero = strstr(document.html, "<section class=watch-hero>");
    const char *hero_end = hero == NULL ? NULL : strstr(hero, "</section>");
    const char *hero_svg = hero == NULL ? NULL : strstr(hero, "<svg");
    bool watch_ok =
        document.route == YOUTUBE_LITE_ROUTE_WATCH
        && document.result_count == 0
        && strstr(document.html, "Fixture video &amp; friends") != NULL
        && strstr(document.html, "Fixture channel") != NULL
        && strstr(document.html, "0:19") != NULL
        && strstr(document.html, "350M views &middot; 2005/04/23<br>People &amp; Blogs") != NULL
        && strstr(document.html,
                  "The first line.<br>Second &lt;line&gt;.") != NULL
        && strstr(document.html, "View full description") != NULL
        && strstr(document.html, "View comments") != NULL
        && strstr(document.html, "Play in native player") == NULL
        && strstr(document.html, "class=play-label") == NULL
        && strstr(
               document.html,
               "tilefinch.local/offline/youtube?id=TFTEST00001") != NULL
        && strstr(document.html, "value=\"PSP &amp; homebrew\"") != NULL
        && strstr(document.html, "<section class=watch-hero>") != NULL
        && strstr(
               document.html,
               "<a class=watch-target autofocus "
               "data-tilefinch-provider-media") != NULL
        /*
         * The overlay badge is painted by the block decoration path, not
         * decoded as an image.  Pin the whole recipe -- 50x38 at radius 12 in
         * #25282b/76%, centred on left 50% / top 64px -- and pin that no
         * inline <svg> comes back inside the play target: an inline SVG only paints when the image
         * pipeline runs, so it disappeared under an image cap.
         */
        && strstr(document.html,
                  ".play-icon{display:block;position:absolute;"
                  "left:50%;top:64px;width:50px;height:38px;"
                  "margin-left:-25px;margin-top:-19px;border-radius:12px;"
                  "background:rgba(37,40,43,.76);z-index:1}") != NULL
        && strstr(document.html,
                  "<span class=play-icon aria-hidden=true></span>") != NULL
        && hero_end != NULL && (hero_svg == NULL || hero_svg > hero_end)
        /* Action vectors retain painted fallbacks independently of the
           mandatory play badge above. */
        && strstr(document.html, "aria-label=\"Save video offline\"") != NULL
        && strstr(document.html, "class=\"action-icon icon-download\"") != NULL
        && strstr(document.html, "<i class=a></i><i class=b></i><i class=c></i>") != NULL
        && strstr(document.html, "fill-opacity") == NULL
        && strstr(document.html,
                  "<span class=play-glyph aria-hidden=true>"
                  "&#9658;</span>") != NULL
        && strstr(document.html, "<span class=mark>") == NULL
        && strstr(document.html,
                  "line-height:32px;text-align:center;") != NULL
        && strstr(document.html,
                  "background:#f00;border:2px solid #fff") == NULL
        && strstr(document.html,
                  "i.ytimg.com/vi/TFTEST00001/hqdefault.jpg\" "
                  "loading=lazy alt=\"\"") != NULL;
    youtube_lite_document_destroy(&document);
    if (!watch_ok || budget.current != 0) return false;

    if (!youtube_lite_build_document(
            &budget,
            "https://www.youtube.com/watch?v=TFTEST00001"
            "&tilefinch_view=description",
            watch_source, sizeof(watch_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite description: %s\n", error);
        return false;
    }
    bool description_ok =
        strstr(document.html,
               "The first line.<br>Second &lt;line&gt;.") != NULL
        && strstr(document.html, "Back to video") != NULL
        && strstr(document.html, "Play in native player") == NULL
        && strstr(document.html, "View comments") == NULL;
    youtube_lite_document_destroy(&document);
    if (!description_ok || budget.current != 0) return false;

    static const char comments_source[] =
        "{\"onResponseReceivedEndpoints\":[{"
        "\"commentsHeaderRenderer\":{\"commentsCount\":{\"runs\":["
        "{\"text\":\"10M\"}]}},\"commentThreadRenderer\":{\"comment\":{"
        "\"commentRenderer\":{\"authorText\":{\"runs\":[{\"text\":"
        "\"@visitor\"}]},\"contentText\":{\"runs\":["
        "{\"text\":\"First & \"},{\"text\":\"best <comment>\"}]},"
        "\"publishedTimeText\":{\"runs\":[{\"text\":\"today\"}]},"
        "\"voteCount\":{\"runs\":[{\"text\":\"42\"}]}}}}},"
        "\"continuationItemRenderer\":{\"continuationEndpoint\":{"
        "\"continuationCommand\":{\"token\":\"MORE+/=\"}}}}]}";
    if (!youtube_lite_build_document_with_comments(
            &budget,
            "https://www.youtube.com/watch?v=TFTEST00001"
            "&tilefinch_view=comments",
            watch_source, sizeof(watch_source) - 1,
            comments_source, sizeof(comments_source) - 1,
            &document, error, sizeof(error))) {
        fprintf(stderr, "youtube lite comments: %s\n", error);
        return false;
    }
    bool comments_ok =
        document.result_count == 0
        && strstr(document.html, "Comments (10M)") != NULL
        && strstr(document.html, "@visitor") != NULL
        && strstr(document.html,
                  "First &amp; best &lt;comment&gt;") != NULL
        && strstr(document.html, "42 likes") != NULL
        && strstr(document.html, "Load more comments") != NULL
        && strstr(document.html, "MORE%2B%2F%3D") != NULL
        && strstr(document.html, "View comments") == NULL;
    youtube_lite_document_destroy(&document);
    return comments_ok && budget.current == 0;
}

static int test_foundation(void)
{
    puts("test: budget");
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    CHECK(strcmp(budget_category_name((BudgetCategory) -1),
                 "uncategorized") == 0
          && strcmp(budget_pressure_reason_name((BudgetPressureReason) -1),
                    "invalid") == 0);

    puts("test: PSP network reinitialization policy");
    CHECK(test_psp_network_reinitialization_policy());
    puts("test: bounded YouTube player response parser");
    CHECK(test_youtube_player_response_parser());
    CHECK(test_youtube_stream_lifetime_ignores_device_clock());
    CHECK(test_youtube_oversized_format_member());
    CHECK(test_youtube_playability_structure_outranks_language());
    puts("test: ranked YouTube audio and subtitle retention");
    CHECK(test_youtube_ranked_track_retention());
    puts("test: bounded YouTube subtitle parser");
    CHECK(test_webvtt_source_policy());
    CHECK(test_youtube_subtitle_parser());
    CHECK(test_youtube_subtitle_text_bounds());
    CHECK(test_youtube_subtitle_truncation_latches());
    puts("test: YouTube subtitle text blocks and windows");
    CHECK(test_youtube_subtitle_windows());
    puts("test: bounded YouTube lightweight page builder");
    CHECK(test_youtube_lite_document_builder(&budget));
    CHECK(test_youtube_lite_long_title_is_marked(&budget) == 0);
    CHECK(test_youtube_lite_lockup_cards() == 0);
    puts("test: YouTube channel pages");
    CHECK(test_youtube_lite_channel_pages() == 0);
    CHECK(test_youtube_portrait_renditions() == 0);
    puts("test: YouTube adapter commit parses cooperatively");
    CHECK(test_youtube_lite_commit_cooperates(&budget));
    CHECK(budget.current == 0);
    puts("test: YouTube live and scheduled broadcast cards");
    CHECK(test_youtube_lite_broadcast_cards() == 0);

    puts("test: incremental HTML parser boundary equivalence");
    CHECK(test_incremental_parser_boundaries(&budget));
    CHECK(test_large_parser_feed_is_cooperative(&budget));
    CHECK(budget.current == 0);

    puts("test: parser insertion journal for MutationObserver");
    CHECK(test_parser_insertion_journal(&budget));
    CHECK(budget.current == 0);

    puts("test: scripting-aware noscript parsing");
    CHECK(test_parser_scripting_noscript_model(&budget));
    CHECK(test_parser_inert_script_payload_policy(&budget));
    CHECK(budget.current == 0);
    puts("test: parser releases large-token storage");
    CHECK(test_parser_releases_large_token_storage(&budget));
    CHECK(test_parser_hands_over_large_raw_text(&budget));
    CHECK(test_parser_streaming_inline_admission(&budget));
    CHECK(budget.current == 0);

    puts("test: visible text emits bounded glyph-script hints");
    CHECK(test_visible_text_glyph_script_hints(&budget));
    CHECK(budget.current == 0);

    puts("test: parser lifecycle close-element checkpoints");
    CHECK(test_parser_lifecycle_hook(&budget));
    CHECK(budget.current == 0);
    puts("test: parser-blocking innerHTML reentrancy");
    CHECK(test_parser_reentrant_inner_html(&budget));
    CHECK(budget.current == 0);
    puts("test: reentrant incumbent DOM mutation owner isolation");
    CHECK(test_reentrant_incumbent_owner_isolation(&budget));

    puts("test: constant-stack deep document and image traversal");
    CHECK(test_deep_document_resource_walkers(&budget));

    puts("test: bounded deterministic response streaming");
    CHECK(test_streaming_replay(&budget));
    CHECK(budget.current == 0);

    puts("test: lab-only response-keyed visual replay");
    CHECK(test_response_keyed_visual_replay(&budget));
    CHECK(budget.current == 0);

    puts("test: streaming base, viewport, and referrer discovery");
    CHECK(test_streaming_navigation_metadata(&budget));
    CHECK(budget.current == 0);

    puts("test: streaming parser-blocking script lifecycle");
    CHECK(test_streaming_navigation_lifecycle(&budget));
    CHECK(budget.current == 0);

    puts("test: streaming stylesheet checkpoint reuse");
    CHECK(test_streaming_stylesheet_checkpoint_reuse(&budget));
    CHECK(test_streaming_loader_input_changes_rebuild(&budget));
    CHECK(budget.current == 0);

    puts("test: streaming allocation-phase recovery sweep");
    CHECK(test_streaming_navigation_allocation_sweep(&budget));
    puts("test: streaming optional work sheds to a static page");
    CHECK(test_streaming_navigation_optional_work_shed(&budget));
    CHECK(budget.current == 0);

    puts("test: bounded image-node cap retains allocation ownership");
    CHECK(test_image_node_cap_ownership(&budget));
    CHECK(test_image_refresh_transfers_shared_ownership(&budget));
    CHECK(test_decoded_media_surface_ownership(&budget));
    CHECK(test_decoded_media_surface_refresh(&budget));
    CHECK(test_decoded_media_surface_replaces_poster(&budget));
    CHECK(test_mutable_surface_cache_invalidation(&budget));
    CHECK(test_picture_source_media_selection(&budget));
    puts("test: bounded inline SVG raster resource");
    CHECK(test_inline_svg_resource(&budget));
    puts("test: inline SVG presentation attributes substitute var()");
    CHECK(test_inline_svg_presentation_var(&budget));
    puts("test: mutation refresh reuses unchanged inline SVG rasters");
    CHECK(test_inline_svg_refresh_reuses_unchanged_rasters(&budget));
    puts("test: committed page shares the loading preview's SVG rasters");
    CHECK(test_inline_svg_preview_abort(&budget));
    CHECK(test_inline_svg_preview_rasters_shared(&budget));
    CHECK(test_image_rebuild_near_budget_releases_unlent_images(&budget));
    CHECK(test_inline_svg_refresh_shares_style_memos(&budget));
    CHECK(test_inline_svg_refresh_reuses_layout_ancestry(&budget));
    CHECK(test_inline_svg_discovery_is_atomic(&budget));
    CHECK(test_visible_inline_svg_priority_resource(&budget));
    CHECK(test_bounded_large_data_svg_resource(&budget));
    puts("test: bounded extreme SVG raster edge");
    CHECK(test_inline_svg_extreme_edge_resource(&budget));
    puts("test: SVG presentation cascade and generic use targets");
    CHECK(test_inline_svg_presentation_resource(&budget));
    puts("test: bounded inline SVG symbol/use raster resource");
    CHECK(test_inline_svg_symbol_use_resource(&budget));
    puts("test: inline SVG use ids resolve once, one rule");
    CHECK(test_inline_svg_use_ids_resolve_once(&budget));
    CHECK(test_external_svg_symbol_use_resource(&budget));
    CHECK(test_external_svg_sprite_indexed_once(&budget));
    CHECK(test_svg_inherits_outer_presentation(&budget));
    CHECK(test_external_svg_file_icons(&budget));
    CHECK(test_inline_svg_placement_styles(&budget));
    CHECK(test_compact_adopted_sheet_indices(&budget));
    CHECK(test_stylesheet_shared_cache_body(&budget));
    CHECK(test_stylesheet_transient_retry_recovers(&budget));
    CHECK(test_stylesheet_transient_retry_cap(&budget));
    CHECK(test_stylesheet_failure_past_full_ledger_is_suppressed(&budget));
    CHECK(test_script_shared_cache_lifetimes(&budget));
    CHECK(test_image_virtual_cancel_bound(&budget));
    CHECK(test_image_virtual_delayed_progress(&budget));
    CHECK(test_zero_font_background_anchor_paints(&budget, 0));
    CHECK(test_zero_font_background_anchor_paints(&budget, 1));
    CHECK(test_zero_font_background_anchor_paints(&budget, 3));
    CHECK(test_zero_font_background_anchor_paints(&budget, 2));
    CHECK(test_zero_font_background_anchor_paints(&budget, 4));
    CHECK(test_generated_pseudo_opacity(&budget));
    CHECK(test_generated_literal_storage_bounds(&budget));
    CHECK(test_image_style_scope(&budget) == 0);
    CHECK(test_image_request_no_progress_bound(&budget));
    CHECK(test_image_request_policy_and_cookies(&budget));
    CHECK(test_decoded_image_cache_partition_and_lifetime(&budget));
    CHECK(budget.current == 0);

    puts("test: installable platform services");
    uint64_t platform_clock = 123456;
    TilefinchPlatformServices platform_services = {
        .context = &platform_clock,
        .wall_time_ns = test_platform_wall,
        .monotonic_time_ns = test_platform_monotonic,
        .monotonic_time_us = test_platform_monotonic_us,
        .secure_random = test_platform_random,
        .read_asset = test_platform_asset,
        .poll_input = test_platform_input,
        .present_rgb565 = test_platform_present,
        .cooperate = test_platform_cooperate
    };
    tilefinch_platform_set_services(&platform_services);
    unsigned char random_bytes[4] = {0};
    unsigned char *asset_bytes = NULL;
    size_t asset_length = 0;
    TilefinchPlatformInput platform_input = {0};
    uint16_t platform_pixel = 0xbeef;
    CHECK(tilefinch_platform_wall_time_ns() == platform_clock
          && tilefinch_platform_monotonic_time_ns() == platform_clock + 1
          && tilefinch_platform_monotonic_time_us() == platform_clock + 2
          && tilefinch_platform_secure_random(random_bytes,
                                           sizeof(random_bytes))
          && random_bytes[0] == 0xa5 && random_bytes[3] == 0xa5
          && tilefinch_platform_read_asset(&budget, "test.asset", 3,
                                        &asset_bytes, &asset_length)
          && asset_length == 3 && memcmp(asset_bytes, "PSP", 3) == 0
          && tilefinch_platform_poll_input(&platform_input)
          && platform_input.buttons == 0x1234
          && platform_input.analog_x == -7 && platform_input.analog_y == 9
          && tilefinch_platform_present_rgb565(&platform_pixel, 1, 1, 1)
          && tilefinch_platform_cooperate("test", 7)
          && !tilefinch_platform_cooperate("wrong", 7));
    budget_free(&budget, asset_bytes);
    tilefinch_platform_set_services(NULL);
    CHECK(budget.current == 0);

    puts("test: division-free pixel and checked viewport math are exact");
    for (unsigned code = 0; code < 32u; code++) {
        CHECK(tilefinch_rgb5_to_u8(code) == code * 255u / 31u);
    }
    for (unsigned code = 0; code < 64u; code++) {
        CHECK(tilefinch_rgb6_to_u8(code) == code * 255u / 63u);
    }
    for (uint32_t value = 0; value <= UINT16_MAX; value++) {
        CHECK(tilefinch_div255_u16(value) == value / 255u);
    }
    for (uint32_t value = 0; value <= UINT32_C(100000); value++) {
        uint32_t root = tilefinch_isqrt_u32(value);
        CHECK((uint64_t) root * root <= value
              && (uint64_t) (root + 1u) * (root + 1u) > value);
    }
    static const uint32_t sqrt_edges[] = {
        UINT32_C(1000000), UINT32_C(2147395600), UINT32_MAX
    };
    for (size_t i = 0; i < sizeof(sqrt_edges) / sizeof(sqrt_edges[0]); i++) {
        uint32_t root = tilefinch_isqrt_u32(sqrt_edges[i]);
        CHECK((uint64_t) root * root <= sqrt_edges[i]
              && (uint64_t) (root + 1u) * (root + 1u) > sqrt_edges[i]);
    }
    static const int scale_values[] = {
        INT_MIN, -1000000000, -983, -481, -1, 0, 1, 479, 980,
        1000000000, INT_MAX
    };
    static const int scale_numerators[] = {1, 3, 480, 983, INT_MAX};
    static const int scale_denominators[] = {1, 2, 480, 983, INT_MAX};
    for (size_t value_index = 0;
         value_index < sizeof(scale_values) / sizeof(scale_values[0]);
         value_index++) {
        for (size_t numerator_index = 0;
             numerator_index < sizeof(scale_numerators)
                               / sizeof(scale_numerators[0]);
             numerator_index++) {
            for (size_t denominator_index = 0;
                 denominator_index < sizeof(scale_denominators)
                                     / sizeof(scale_denominators[0]);
                 denominator_index++) {
                int value = scale_values[value_index];
                int numerator = scale_numerators[numerator_index];
                int denominator = scale_denominators[denominator_index];
                int64_t product = (int64_t) value * numerator;
                int64_t floor64 = product >= 0
                    ? product / denominator
                    : -((-product + denominator - 1) / denominator);
                int64_t ceil64 = product >= 0
                    ? (product + denominator - 1) / denominator
                    : -((-product) / denominator);
                if (floor64 < INT_MIN || floor64 > INT_MAX
                    || ceil64 < INT_MIN || ceil64 > INT_MAX) continue;
                int expected_floor = (int) floor64;
                int expected_ceil = (int) ceil64;
                CHECK(viewport_scale_floor(value, numerator, denominator)
                          == expected_floor
                      && viewport_scale_ceil(value, numerator, denominator)
                          == expected_ceil);
            }
        }
    }

    void *probe = budget_malloc(&budget, 64);
    CHECK(probe != NULL);
    probe = budget_realloc(&budget, probe, 128);
    CHECK(probe != NULL && budget_usable_size(probe) == 128);
    CHECK(budget_malloc(&budget, 32 * MIB) == NULL);
    budget_free(&budget, probe);
    unsigned char *zero_calloc = budget_calloc(&budget, 0, 32);
    CHECK(zero_calloc != NULL && budget_usable_size(zero_calloc) == 1
          && zero_calloc[0] == 0);
    budget_free(&budget, zero_calloc);

    puts("test: cache-line Budget allocations isolate shared payloads");
    size_t cacheline_before = budget.current;
    unsigned char *cacheline_probe = budget_malloc_cacheline_category(
        &budget, BUDGET_CATEGORY_RESOURCE, 65u);
    CHECK(cacheline_probe != NULL
          && ((uintptr_t) cacheline_probe & 63u) == 0u
          && budget_usable_size(cacheline_probe) == 65u
          && budget_owns(&budget, cacheline_probe)
          && budget.current > cacheline_before + 65u);
    if (cacheline_probe != NULL) {
        memset(cacheline_probe, 0x6d, 65u);
        CHECK(cacheline_probe[0] == 0x6d && cacheline_probe[64] == 0x6d);
        CHECK(budget_realloc(&budget, cacheline_probe, 128u) == NULL
              && budget_owns(&budget, cacheline_probe));
        budget_free(&budget, cacheline_probe);
    }
    CHECK(budget.current == cacheline_before);

    puts("test: empty-ledger recovery remains diagnosable");
    Budget repair_budget;
    budget_init(&repair_budget, 1024);
    void *repair_probe = budget_malloc(&repair_budget, 32);
    CHECK(repair_probe != NULL);
    repair_budget.current++;
    budget_free(&repair_budget, repair_probe);
    CHECK(repair_budget.current == 0
          && repair_budget.accounting_repair_count == 1
          && !budget_categories_reconcile(&repair_budget));

    puts("test: allocator ownership rejects cross-budget operations");
    Budget owner_a, owner_b;
    budget_init(&owner_a, 1024);
    budget_init(&owner_b, 1024);
    unsigned char *owned = budget_malloc(&owner_a, 32);
    CHECK(owned != NULL && budget_owns(&owner_a, owned)
          && !budget_owns(&owner_b, owned)
          && !budget_owns(NULL, owned)
          && !budget_owns(&owner_a, NULL));
    memset(owned, 0x5a, 32);
    size_t owner_a_current = owner_a.current;
    size_t owner_a_allocations = owner_a.allocation_count;
    budget_free(&owner_b, owned);
    CHECK(budget_owns(&owner_a, owned)
          && owner_a.current == owner_a_current
          && owner_a.allocation_count == owner_a_allocations
          && owner_a.free_count == 0
          && owner_b.current == 0 && owner_b.allocation_count == 0
          && owner_b.free_count == 0 && owned[0] == 0x5a
          && owned[31] == 0x5a);
    CHECK(budget_realloc(&owner_b, owned, 64) == NULL
          && budget_owns(&owner_a, owned)
          && budget_usable_size(owned) == 32
          && owner_a.current == owner_a_current
          && owner_a.allocation_count == owner_a_allocations
          && owner_a.free_count == 0
          && owner_b.current == 0 && owner_b.allocation_count == 0
          && owner_b.free_count == 0 && owner_b.failure_count == 0
          && owned[0] == 0x5a && owned[31] == 0x5a);
    CHECK(budget_realloc(&owner_b, owned, 0) == NULL
          && budget_owns(&owner_a, owned)
          && budget_usable_size(owned) == 32
          && owner_a.current == owner_a_current
          && owner_a.free_count == 0 && owner_b.free_count == 0);
    budget_free(&owner_a, owned);
    CHECK(owner_a.current == 0 && owner_a.free_count == 1
          && owner_b.current == 0 && owner_b.free_count == 0);

    puts("test: process-global Lexbor allocator ownership is non-replacing");
    Budget lexbor_a, lexbor_b;
    budget_init(&lexbor_a, 4 * MIB);
    budget_init(&lexbor_b, 4 * MIB);
    PocDocument live_lexbor_document = {0};
    static const char live_lexbor_html[] =
        "<!doctype html><title>owned</title><body>live";
    CHECK(budget_install_lexbor(&lexbor_a)
          && budget_lexbor_is_installed(&lexbor_a));
    CHECK(document_parse(&live_lexbor_document, &lexbor_a,
                         live_lexbor_html,
                         sizeof(live_lexbor_html) - 1, 16));
    CHECK(!budget_install_lexbor(&lexbor_b));
    CHECK(!budget_uninstall_lexbor(&lexbor_a)
          && budget_lexbor_is_installed(&lexbor_a));
    DocumentParser wrong_owner_parser;
    CHECK(!document_parser_begin(&wrong_owner_parser, &lexbor_b)
          && wrong_owner_parser.budget == NULL
          && lexbor_b.current == 0);
    document_parser_abort(&wrong_owner_parser);
    document_destroy(&live_lexbor_document);
    CHECK(lexbor_a.current == 0
          && budget_install_lexbor(&lexbor_b)
          && budget_lexbor_is_installed(&lexbor_b));
    PocDocument second_owner_document = {0};
    CHECK(document_parse(&second_owner_document, &lexbor_b,
                         live_lexbor_html,
                         sizeof(live_lexbor_html) - 1, 16));
    document_destroy(&second_owner_document);
    CHECK(lexbor_b.current == 0
          && budget_uninstall_lexbor(&lexbor_b)
          && !budget_lexbor_is_installed(&lexbor_b)
          && budget_install_lexbor(&budget));

    puts("test: allocation category reconciliation");
    void *dom_probe = budget_malloc_category(
        &budget, BUDGET_CATEGORY_DOM, 17);
    void *layout_probe = budget_calloc_category(
        &budget, BUDGET_CATEGORY_LAYOUT, 3, 11);
    CHECK(dom_probe != NULL && layout_probe != NULL
          && budget_categories_reconcile(&budget)
          && budget.categories[BUDGET_CATEGORY_DOM].active_allocations == 1
          && budget.categories[BUDGET_CATEGORY_LAYOUT].active_allocations == 1
          && budget.categories[BUDGET_CATEGORY_DOM].current > 17
          && budget.categories[BUDGET_CATEGORY_LAYOUT].current > 33);
    size_t dom_charge = budget.categories[BUDGET_CATEGORY_DOM].current;
    dom_probe = budget_realloc_category(
        &budget, BUDGET_CATEGORY_STYLE, dom_probe, 49);
    CHECK(dom_probe != NULL && budget_categories_reconcile(&budget)
          && budget.categories[BUDGET_CATEGORY_DOM].current
             == dom_charge + 32
          && budget.categories[BUDGET_CATEGORY_STYLE].current == 0);
    budget_free(&budget, layout_probe);
    budget_free(&budget, dom_probe);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget)
          && budget.categories[BUDGET_CATEGORY_DOM].active_allocations == 0
          && budget.categories[BUDGET_CATEGORY_LAYOUT].active_allocations == 0);
    puts("test: category-scoped parser rollback preserves session ownership");
    uint64_t parser_checkpoint = budget_checkpoint(&budget);
    char *parser_owned = budget_malloc_category(
        &budget, BUDGET_CATEGORY_DOM, 32);
    char *session_owned = budget_malloc_category(
        &budget, BUDGET_CATEGORY_SESSION, 32);
    CHECK(parser_owned != NULL && session_owned != NULL);
    memcpy(session_owned, "session-survives", 17);
    budget_rollback_category(&budget, parser_checkpoint,
                             BUDGET_CATEGORY_DOM);
    CHECK(strcmp(session_owned, "session-survives") == 0
          && budget.categories[BUDGET_CATEGORY_DOM].active_allocations == 0
          && budget.categories[BUDGET_CATEGORY_SESSION].active_allocations == 1
          && budget_categories_reconcile(&budget));
    budget_free(&budget, session_owned);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    puts("test: allocation-owner rollback isolates overlapping DOM work");
    BudgetAllocationOwner parser_owner = BUDGET_ALLOCATION_OWNER_NONE;
    CHECK(budget_allocation_owner_create(&budget, &parser_owner));
    BudgetAllocationOwner previous_owner = budget_allocation_owner_enter(
        &budget, parser_owner);
    char *candidate_dom = budget_malloc_category(
        &budget, BUDGET_CATEGORY_DOM, 32);
    budget_allocation_owner_leave(&budget, previous_owner);
    candidate_dom = budget_realloc_category(
        &budget, BUDGET_CATEGORY_DOM, candidate_dom, 64);
    char *incumbent_dom = budget_malloc_category(
        &budget, BUDGET_CATEGORY_DOM, 32);
    CHECK(candidate_dom != NULL && incumbent_dom != NULL);
    memcpy(incumbent_dom, "incumbent-survives", 19);
    budget_rollback_owner_category(&budget, parser_owner,
                                   BUDGET_CATEGORY_DOM);
    CHECK(strcmp(incumbent_dom, "incumbent-survives") == 0
          && budget.active_allocation_owner
                 == BUDGET_ALLOCATION_OWNER_NONE
          && budget.categories[BUDGET_CATEGORY_DOM].active_allocations == 1
          && budget_categories_reconcile(&budget));
    budget_free(&budget, incumbent_dom);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    puts("test: owner rollback tracks >32 concurrent owners and falls back cleanly");
    {
        BudgetAllocationOwner owners[40];
        void *ptrs[40];
        for (size_t i = 0; i < 40u; i++) {
            CHECK(budget_allocation_owner_create(&budget, &owners[i]));
            BudgetAllocationOwner prev = budget_allocation_owner_enter(
                &budget, owners[i]);
            ptrs[i] = budget_malloc_category(&budget, BUDGET_CATEGORY_DOM, 32);
            budget_allocation_owner_leave(&budget, prev);
            CHECK(ptrs[i] != NULL);
        }
        /* Roll back an untracked overflow owner (index 38) and a tracked one (index 2). */
        budget_rollback_owner_category(&budget, owners[38], BUDGET_CATEGORY_DOM);
        budget_rollback_owner_category(&budget, owners[2], BUDGET_CATEGORY_DOM);
        ptrs[38] = NULL;
        ptrs[2] = NULL;
        CHECK(budget.categories[BUDGET_CATEGORY_DOM].active_allocations == 38u
              && budget_categories_reconcile(&budget));
        for (size_t i = 0; i < 40u; i++) {
            if (ptrs[i] != NULL) budget_free(&budget, ptrs[i]);
        }
        CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    }
    puts("test: owner charge census isolates allocation windows and categories");
    previous_owner = budget_allocation_owner_enter(&budget, parser_owner);
    void *older_owned = budget_malloc_category(&budget, BUDGET_CATEGORY_DOM, 32);
    uint64_t owner_checkpoint = budget_checkpoint(&budget);
    size_t charge_before = budget.current;
    void *aligned_owned = budget_malloc_cacheline_category(
        &budget, BUDGET_CATEGORY_DOM, 65);
    size_t aligned_charge = budget.current - charge_before;
    void *other_category = budget_malloc_category(
        &budget, BUDGET_CATEGORY_SESSION, 16);
    budget_allocation_owner_leave(&budget, previous_owner);
    void *other_owner = budget_malloc_category(&budget, BUDGET_CATEGORY_DOM, 32);
    CHECK(older_owned != NULL && aligned_owned != NULL
          && other_category != NULL && other_owner != NULL);
    CHECK(budget_owner_category_bytes_since(&budget, parser_owner,
              BUDGET_CATEGORY_DOM, owner_checkpoint) == aligned_charge);
    budget_free(&budget, aligned_owned);
    CHECK(budget_owner_category_bytes_since(&budget, parser_owner,
              BUDGET_CATEGORY_DOM, owner_checkpoint) == 0);
    budget_free(&budget, other_owner);
    budget_free(&budget, other_category);
    budget_free(&budget, older_owned);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    puts("test: allocation-free pressure telemetry");
    size_t allocation_count_before_pressure = budget.allocation_count;
    CHECK(!budget_pressure_required(&budget, 1 * MIB, 1 * MIB));
    budget_record_pressure(&budget, BUDGET_PRESSURE_TILE, 4096, 1024);
    budget_record_pressure(&budget, BUDGET_PRESSURE_TILE, 2048, 0);
    budget_record_pressure(&budget, BUDGET_PRESSURE_CACHE, 8192, 4096);
    CHECK(budget.pressure_decisions == 3
          && budget.pressure_avoided_bytes == 14336
          && budget.pressure_saved_bytes == 5120
          && budget.pressure[BUDGET_PRESSURE_TILE].decisions == 2
          && budget.pressure[BUDGET_PRESSURE_TILE].avoided_bytes == 6144
          && budget.pressure[BUDGET_PRESSURE_CACHE].saved_bytes == 4096
          && budget.allocation_count == allocation_count_before_pressure
          && budget.current == 0);
    puts("test: deterministic allocator failure and recovery");
    size_t injected_before = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 1);
    void *injection_first = budget_malloc(&budget, 24);
    CHECK(injection_first != NULL && budget_malloc(&budget, 24) == NULL
          && budget.injected_failure_count == injected_before + 1);
    void *injection_recovered = budget_malloc(&budget, 24);
    CHECK(injection_recovered != NULL);
    budget_inject_failure_after(&budget, 0);
    CHECK(budget_realloc(&budget, injection_recovered, 48) == NULL
          && budget_usable_size(injection_recovered) == 24);
    injection_recovered = budget_realloc(&budget, injection_recovered, 48);
    CHECK(injection_recovered != NULL
          && budget_usable_size(injection_recovered) == 48);
    budget_free(&budget, injection_first);
    budget_free(&budget, injection_recovered);
    CHECK(budget.current == 0);

    puts("test: deterministic transport failure reporting");
    static const FetchInjectedFailure transport_failures[] = {
        FETCH_INJECT_TIMEOUT, FETCH_INJECT_TLS, FETCH_INJECT_REDIRECT,
        FETCH_INJECT_TRUNCATED, FETCH_INJECT_CANCELLED
    };
    static const char *transport_errors[] = {
        "injected transport timeout", "injected TLS failure",
        "injected redirect failure",
        "injected truncated response", "injected request cancellation"
    };
    for (size_t i = 0; i < sizeof(transport_failures)
                           / sizeof(transport_failures[0]); i++) {
        FetchResult injected = {0};
        fetch_inject_failure_once(transport_failures[i]);
        CHECK(!fetch_url(&budget, "https://injected.invalid/", 1024, 100,
                         &injected)
              && strcmp(injected.error, transport_errors[i]) == 0
              && injected.timed_out
                 == (transport_failures[i] == FETCH_INJECT_TIMEOUT));
        fetch_result_destroy(&injected);
    }
    CHECK(budget.current == 0);

    puts("test: bounded HTTP cache policy, eviction, and OOM recovery");
    BrowserSession cache_policy_session;
    static const unsigned char cache_old[] = "old-data";
    static const unsigned char cache_new[] = "new-data";
    CHECK(browser_session_init(&cache_policy_session, &budget, 24)
          && browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/fresh", cache_old,
              sizeof(cache_old) - 1, "v1", NULL, "text/plain",
              "public, max-age=10", "accept-encoding", UINT64_C(100)));
    const BrowserCacheEntry *cache_match = NULL;
    CHECK(browser_session_cache_match_http(
              &cache_policy_session, "https://cache.test/fresh",
              UINT64_C(9000000100), &cache_match) == BROWSER_CACHE_FRESH
          && cache_match != NULL
          && browser_session_cache_match_http(
              &cache_policy_session, "https://cache.test/fresh",
              UINT64_C(11000000100), &cache_match) == BROWSER_CACHE_STALE
          && browser_session_cache_revalidate(
              &cache_policy_session, "https://cache.test/fresh", "", "",
              UINT64_C(11000000100))
          && browser_session_cache_match_http(
              &cache_policy_session, "https://cache.test/fresh",
              UINT64_C(20000000100), &cache_match) == BROWSER_CACHE_FRESH);
    budget_inject_failure_after(&budget, 0);
    CHECK(!browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/fresh", cache_new,
              sizeof(cache_new) - 1, "v2", NULL, "text/plain",
              "max-age=20", NULL, UINT64_C(200))
          && browser_session_cache_get(
              &cache_policy_session, "https://cache.test/fresh", NULL, NULL)
          && cache_match != NULL
          && memcmp(cache_match->data, cache_old, sizeof(cache_old) - 1) == 0
          && browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/fresh", cache_new,
              sizeof(cache_new) - 1, "v2", NULL, "text/plain",
              "no-cache, must-revalidate", NULL, UINT64_C(200))
          && browser_session_cache_match_http(
              &cache_policy_session, "https://cache.test/fresh",
              UINT64_C(201), &cache_match) == BROWSER_CACHE_STALE);
    CHECK(!browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/fresh", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "no-store", NULL, 0)
          && !browser_session_cache_get(
              &cache_policy_session, "https://cache.test/fresh", NULL, NULL)
          && !browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/vary", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "max-age=10", "*", 0)
          && !browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/vary-origin",
              cache_old, sizeof(cache_old) - 1, NULL, NULL, NULL,
              "max-age=10", "origin", 0));
    unsigned char *classic_origin_data =
        budget_malloc(&budget, sizeof(cache_old) - 1);
    CHECK(classic_origin_data != NULL);
    memcpy(classic_origin_data, cache_old, sizeof(cache_old) - 1);
    BrowserSharedBody *classic_origin_body = browser_shared_body_take(
        &budget, classic_origin_data, sizeof(cache_old) - 1);
    TilefinchRequestContext classic_context = {
        .target_url = "https://cache.test/classic-vary-origin",
        .initiator_url = "https://page.test/",
        .top_level_url = "https://page.test/",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchResourceGrant classic_grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .corp = TILEFINCH_CORP_UNSPECIFIED
    };
    CHECK(classic_origin_body != NULL
          && browser_session_cache_put_http_shared_classic_script(
              &cache_policy_session,
              "https://cache.test/classic-vary-origin",
              classic_origin_body, NULL, NULL, "text/javascript",
              "max-age=10", "Accept-Encoding, Origin", 0,
              &classic_context, &classic_grant));
    browser_shared_body_release(classic_origin_body);
    CHECK(browser_session_cache_match_http(
              &cache_policy_session,
              "https://cache.test/classic-vary-origin", 1,
              &cache_match) == BROWSER_CACHE_MISS
          && browser_session_cache_match_classic_script(
              &cache_policy_session,
              "https://cache.test/classic-vary-origin", &classic_context, 1,
              &cache_match) == BROWSER_CACHE_FRESH
          && cache_match != NULL
          && browser_session_classic_script_bytecode_put(
              &cache_policy_session,
              "https://cache.test/classic-vary-origin",
              cache_old, sizeof(cache_old) - 1,
              cache_new, sizeof(cache_new) - 1));
    BrowserSharedBody *classic_bytecode =
        browser_session_classic_script_bytecode_acquire(
            &cache_policy_session,
            "https://cache.test/classic-vary-origin",
            cache_old, sizeof(cache_old) - 1);
    CHECK(classic_bytecode != NULL
          && classic_bytecode->length == sizeof(cache_new) - 1
          && memcmp(classic_bytecode->data, cache_new,
                    sizeof(cache_new) - 1) == 0);
    browser_shared_body_release(classic_bytecode);
    CHECK(browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/a", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "immutable", NULL, 0)
          && browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/b", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "immutable", NULL, 0)
          && browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/c", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "immutable", NULL, 0)
          && browser_session_cache_put_http(
              &cache_policy_session, "https://cache.test/d", cache_old,
              sizeof(cache_old) - 1, NULL, NULL, NULL, "immutable", NULL, 0)
          && cache_policy_session.cache_bytes <= 24
          && cache_policy_session.cache_evictions >= 1);
    browser_session_destroy(&cache_policy_session);
    CHECK(budget.current == 0);
    size_t pool_baseline = budget.current;
    BudgetQuickJSPool *quickjs_pool = budget_quickjs_pool_create(&budget);
    CHECK(quickjs_pool != NULL);
    JSRuntime *pool_runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), quickjs_pool);
    CHECK(pool_runtime != NULL);
    JS_SetMemoryLimit(pool_runtime, 4 * MIB);
    JSContext *pool_context = JS_NewContext(pool_runtime);
    CHECK(pool_context != NULL);
    static const char pool_source[] =
        "let total=0;for(let i=0;i<1000;i++){const f=x=>x+i;total+=f(1)};"
        "let truth=0;for(let i=0;i<100000;i++){if(!![])truth++;"
        "if(!{})truth=-1000000;}globalThis.poolSummary=total+truth;";
    JSValue pool_value = JS_Eval(pool_context, pool_source,
                                 sizeof(pool_source) - 1,
                                 "<pool-test>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(pool_value));
    JS_FreeValue(pool_context, pool_value);
    JSValue pool_global = JS_GetGlobalObject(pool_context);
    JSValue pool_summary = JS_GetPropertyStr(pool_context, pool_global,
                                             "poolSummary");
    int64_t pool_summary_value = 0;
    CHECK(JS_ToInt64(pool_context, &pool_summary_value, pool_summary) == 0
          && pool_summary_value == 600500);
    JS_FreeValue(pool_context, pool_summary);
    JS_FreeValue(pool_context, pool_global);
    CHECK(budget_quickjs_pool_reserved_peak(quickjs_pool) > 0);
    /* The pool hands out QuickJS's 4 KiB arenas and its >504-byte
       blocks; the engine carves every small object from those arenas
       itself, so the 1,000 closures above do not reach the pool one by
       one. (quickjs.c routes everything to the pool under
       __SANITIZE_ADDRESS__, JS_MALLOC_LARGE_BLOCKS_ONLY; GCC defines it
       for AddressSanitizer, Apple clang does not.) */
    BudgetQuickJSActivity pool_activity;
    budget_quickjs_pool_activity(quickjs_pool, &pool_activity);
    CHECK(pool_activity.pool_fresh_blocks > 0
          && pool_activity.pool_blocks >= pool_activity.pool_fresh_blocks);
#if !defined(__SANITIZE_ADDRESS__)
    CHECK(pool_activity.pool_blocks < 1000);
#endif
    JS_FreeContext(pool_context);
    JS_FreeRuntime(pool_runtime);
    size_t pool_before_trim = budget.current;
    CHECK(budget_quickjs_pool_trim(quickjs_pool, 0) > 0
          && budget.current < pool_before_trim);
    CHECK(budget_quickjs_pool_destroy(quickjs_pool));
    CHECK(budget.current == pool_baseline);
    puts("test: exported Bellard allocator enforces the configured limit");
    const JSMallocFunctions *plain_allocator = budget_quickjs_allocator();
    JSMallocState plain_state = {
        .malloc_limit = 100,
        .opaque = &budget
    };
    void *plain_value = plain_allocator->js_malloc(&plain_state, 64);
    CHECK(plain_value != NULL && plain_state.malloc_count == 1
          && plain_state.malloc_size == 64
          && plain_allocator->js_malloc(&plain_state, 37) == NULL
          && plain_allocator->js_realloc(
                 &plain_state, plain_value, 101) == NULL);
    plain_value = plain_allocator->js_realloc(
        &plain_state, plain_value, 32);
    CHECK(plain_value != NULL && plain_state.malloc_count == 1
          && plain_state.malloc_size == 32);
    plain_allocator->js_free(&plain_state, plain_value);
    CHECK(plain_state.malloc_count == 0 && plain_state.malloc_size == 0
          && budget.current == pool_baseline);

    puts("test: Bellard QuickJS pool enforces the configured active limit");
    BudgetQuickJSPool *limited_pool = budget_quickjs_pool_create(&budget);
    const JSMallocFunctions *limited_allocator =
        budget_quickjs_pool_allocator();
    JSMallocState limited_state = {
        .malloc_limit = 100,
        .opaque = limited_pool
    };
    CHECK(limited_pool != NULL && limited_allocator != NULL);
    void *limited_value = limited_allocator->js_malloc(&limited_state, 64);
    CHECK(limited_value != NULL && limited_state.malloc_count == 1
          && limited_state.malloc_size == 64);
    void *limited_resized = limited_allocator->js_realloc(
        &limited_state, limited_value, 96);
    CHECK(limited_resized != NULL && limited_state.malloc_count == 1
          && limited_state.malloc_size == 96);
    limited_value = limited_resized;
    CHECK(limited_allocator->js_realloc(
              &limited_state, limited_value, 101) == NULL
          && limited_state.malloc_count == 1
          && limited_state.malloc_size == 96);
    CHECK(limited_allocator->js_malloc(&limited_state, 5) == NULL
          && limited_state.malloc_count == 1
          && limited_state.malloc_size == 96);
    limited_resized = limited_allocator->js_realloc(
        &limited_state, limited_value, 32);
    CHECK(limited_resized != NULL && limited_state.malloc_count == 1
          && limited_state.malloc_size == 32);
    limited_value = limited_resized;
    void *limited_second = limited_allocator->js_realloc(
        &limited_state, NULL, 68);
    CHECK(limited_second != NULL && limited_state.malloc_count == 2
          && limited_state.malloc_size == 100);
    CHECK(limited_allocator->js_realloc(
              &limited_state, limited_second, 69) == NULL
          && limited_state.malloc_count == 2
          && limited_state.malloc_size == 100);
    limited_allocator->js_free(&limited_state, limited_second);
    CHECK(limited_state.malloc_count == 1 && limited_state.malloc_size == 32);
    CHECK(limited_allocator->js_realloc(
              &limited_state, limited_value, 0) == NULL
          && limited_state.malloc_count == 0
          && limited_state.malloc_size == 0
          && limited_allocator->js_malloc(&limited_state, 0) == NULL
          && limited_allocator->js_realloc(
                 &limited_state, NULL, 0) == NULL);
    puts("test: QuickJS pool preserves deterministic injected OOM");
    limited_state.malloc_limit = 1024;
    size_t pool_injected_before = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 0);
    CHECK(limited_allocator->js_malloc(&limited_state, 257) == NULL
          && budget.injected_failure_count == pool_injected_before + 1
          && limited_state.malloc_count == 0);
    void *injected_pool_value =
        limited_allocator->js_malloc(&limited_state, 257);
    CHECK(injected_pool_value != NULL && limited_state.malloc_count == 1);
    limited_allocator->js_free(&limited_state, injected_pool_value);
    pool_injected_before = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 0);
    CHECK(limited_allocator->js_malloc(&limited_state, 257) == NULL
          && budget.injected_failure_count == pool_injected_before + 1
          && limited_state.malloc_count == 0);
    injected_pool_value = limited_allocator->js_malloc(
        &limited_state, 257);
    CHECK(injected_pool_value != NULL && limited_state.malloc_count == 1);
    limited_allocator->js_free(&limited_state, injected_pool_value);
    CHECK(budget_quickjs_pool_trim(limited_pool, 0) > 0
          && budget_quickjs_pool_destroy(limited_pool)
          && budget.current == pool_baseline);
    char resolved[256];
    CHECK(fetch_resolve_url("https://en.wikipedia.org/wiki/PSP",
                            "../wiki/Sony", resolved, sizeof(resolved)));
    CHECK(strcmp(resolved, "https://en.wikipedia.org/wiki/Sony") == 0);
    CHECK(fetch_resolve_url("https://en.wikipedia.org/wiki/PSP",
                            "//commons.wikimedia.org/example", resolved,
                            sizeof(resolved)));
    CHECK(strcmp(resolved, "https://commons.wikimedia.org/example") == 0);
    CHECK(fetch_resolve_url("https://example.com/a/b?old=1", "/root?q=2",
                            resolved, sizeof(resolved)));
    CHECK(strcmp(resolved, "https://example.com/root?q=2") == 0);
    char referrer[256];
    CHECK(fetch_compute_referrer(
              "https://example.com/path?x=1#fragment",
              "https://other.test/resource", "same-origin",
              referrer, sizeof(referrer))
          && referrer[0] == '\0');
    CHECK(fetch_compute_referrer(
              "https://example.com/path?x=1#fragment",
              "https://example.com/resource", "same-origin",
              referrer, sizeof(referrer))
          && strcmp(referrer, "https://example.com/path?x=1") == 0);
    CHECK(fetch_compute_referrer(
              "https://example.com/path?x=1",
              "https://other.test/resource", "",
              referrer, sizeof(referrer))
          && strcmp(referrer, "https://example.com/") == 0);
    CHECK(fetch_compute_referrer(
              "https://example.com/path", "http://other.test/resource",
              "strict-origin", referrer, sizeof(referrer))
          && referrer[0] == '\0');
    FetchResult header_probe = {0};
    static const char header_block[] =
        "content-type: text/html\nreferrer-policy: same-origin\n";
    memcpy(header_probe.response_headers, header_block,
           sizeof(header_block) - 1);
    header_probe.response_headers_length = sizeof(header_block) - 1;
    CHECK(fetch_response_header_value(
              &header_probe, "Referrer-Policy",
              referrer, sizeof(referrer))
          && strcmp(referrer, "same-origin") == 0);

    puts("test: external stylesheet link media filtering");
    static const char media_link_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<link rel=stylesheet media='screen and (min-width: 768px)' "
        "href='https://fixture.test/desktop.css'><body>MEDIA</body>";
    static const unsigned char media_link_css[] =
        "body{color:#ff0000}";
    PocDocument media_link_document;
    Stylesheet media_link_sheet;
    ExternalStylesheetStats media_link_stats;
    BrowserSession media_link_session;
    CHECK(document_parse(&media_link_document, &budget, media_link_page,
                         strlen(media_link_page), 8)
          && stylesheet_build(&media_link_sheet, &budget,
                              &media_link_document, 480)
          && browser_session_init(&media_link_session, &budget, 16 * 1024)
          && test_cache_put_stylesheet(
              &media_link_session,
              "https://fixture.test/desktop.css",
              media_link_css, sizeof(media_link_css) - 1,
              NULL)
          && stylesheets_load_external(
              &media_link_document, &media_link_sheet, &budget,
              "https://fixture.test/", 2, 64u * 1024u, 64u * 1024u, 1000,
              NULL, &media_link_session, &media_link_stats)
          && media_link_stats.discovered == 1
          && media_link_stats.attempted == 1
          && media_link_stats.loaded == 1
          && media_link_stats.cache_hits == 1
          && media_link_stats.skipped_media == 1
          && media_link_stats.rules_added == 0);
    browser_session_destroy(&media_link_session);
    stylesheet_destroy(&media_link_sheet);
    document_destroy(&media_link_document);
    CHECK(budget.current == 0);

    puts("test: cooperative resource discovery and cancellation");
    char resource_page[16384] = "<!doctype html><body>";
    size_t resource_length = strlen(resource_page);
    for (size_t i = 0; i < 600; i++) {
        int written = snprintf(
            resource_page + resource_length,
            sizeof(resource_page) - resource_length,
            "<div>%zu</div>", i);
        CHECK(written > 0
              && (size_t) written
                 < sizeof(resource_page) - resource_length);
        resource_length += (size_t) written;
    }
    CHECK(resource_length + sizeof("</body>") < sizeof(resource_page));
    memcpy(resource_page + resource_length, "</body>", sizeof("</body>"));
    resource_length += sizeof("</body>") - 1;
    PocDocument resource_document;
    Stylesheet resource_sheet;
    CHECK(document_parse(&resource_document, &budget, resource_page,
                         resource_length, 31)
          && stylesheet_build(&resource_sheet, &budget,
                              &resource_document, 480));
    size_t resource_baseline = budget.current;
    LayoutCooperateProbe resource_probe = {.cancel_resource_at = 1};
    TilefinchPlatformServices resource_services = {
        .context = &resource_probe,
        .cooperate = test_layout_cooperate
    };
    tilefinch_platform_set_services(&resource_services);
    ExternalStylesheetStats resource_stats;
    CHECK(!stylesheets_load_external(
              &resource_document, &resource_sheet, &budget,
              "https://resource.test/", 2, 64u * 1024u, 64u * 1024u,
              1000, NULL, NULL, &resource_stats)
          && resource_probe.resource_calls == 1
          && budget.current == resource_baseline);
    resource_probe = (LayoutCooperateProbe) {0};
    CHECK(stylesheets_load_external(
              &resource_document, &resource_sheet, &budget,
              "https://resource.test/", 2, 64u * 1024u, 64u * 1024u,
              1000, NULL, NULL, &resource_stats)
          && resource_probe.resource_calls >= 2
          && resource_stats.cooperative_yields
             == resource_probe.resource_calls
          && resource_stats.work_units > 600
          && resource_stats.max_slice_work_units <= 256
          && budget.current == resource_baseline);
    tilefinch_platform_set_services(NULL);
    stylesheet_destroy(&resource_sheet);
    document_destroy(&resource_document);
    CHECK(budget.current == 0);

    puts("test: mobile viewport policy and root horizontal overflow");
    static const char declared_viewport_page[] =
        "<!doctype html><meta name=VIEWPORT "
        "content='initial-scale=1,width = device-width'><body></body>";
    static const char numeric_viewport_page[] =
        "<!doctype html><meta name=viewport content='width=720'><body></body>";
    static const char legacy_viewport_page[] =
        "<!doctype html><style>body{margin:0}#wide{min-width:900px;height:10px}"
        "</style><body><div id=wide></div></body>";
    static const char mobile_doctype_page[] =
        "<!DOCTYPE html PUBLIC '-//WAPFORUM//DTD XHTML Mobile 1.0//EN' "
        "'http://www.wapforum.org/DTD/xhtml-mobile10.dtd'>"
        "<html xmlns='http://www.w3.org/1999/xhtml'><body></body></html>";
    PocDocument declared_viewport_document;
    PocDocument numeric_viewport_document;
    PocDocument legacy_viewport_document;
    PocDocument mobile_doctype_document;
    MobileViewport viewport;
    static const struct { const char *content; int width; } scale_cases[] = {
        { "initial-scale=1.0,maximum-scale=1.0,user-scalable=no", 480 },
        { "initial-scale=.5", 960 },
        { "INITIAL-SCALE=2", 240 },
        { "initial-scale=1;width=720", 720 },
        { "width=720;initial-scale=1", 720 },
        { "width=bogus,initial-scale=1", 480 },
        { "initial-scale=0", 980 },
        { "initial-scale=-1", 980 },
        { "initial-scale=NaN", 980 },
        { "initial-scale=Infinity", 980 },
        { "maximum-scale=1,user-scalable=no", 980 },
        { "initial-scale=bogus", 980 }
    };
    for (size_t i = 0; i < sizeof(scale_cases) / sizeof(scale_cases[0]); i++) {
        char html[192];
        int length = snprintf(html, sizeof(html),
            "<!doctype html><meta name=viewport content='%s'><body></body>",
            scale_cases[i].content);
        PocDocument scale_document;
        CHECK(length > 0 && (size_t) length < sizeof(html));
        CHECK(document_parse(&scale_document, &budget, html, (size_t) length, 17)
              && document_mobile_viewport(&scale_document, 480, 980, &viewport)
              && viewport.declared
              && viewport.layout_width == scale_cases[i].width);
        document_destroy(&scale_document);
    }
    CHECK(document_parse(&declared_viewport_document, &budget,
                         declared_viewport_page,
                         strlen(declared_viewport_page), 17)
          && document_mobile_viewport(&declared_viewport_document, 480, 980,
                                      &viewport)
          && viewport.declared && viewport.device_width
          && viewport.layout_width == 480
          && viewport.scale_numerator == 1
          && viewport.scale_denominator == 1);
    CHECK(document_parse(&numeric_viewport_document, &budget,
                         numeric_viewport_page,
                         strlen(numeric_viewport_page), 17)
          && document_mobile_viewport(&numeric_viewport_document, 480, 980,
                                      &viewport)
          && viewport.declared && !viewport.device_width
          && viewport.layout_width == 720
          && viewport.scale_numerator == 480
          && viewport.scale_denominator == 720);
    CHECK(document_parse(&legacy_viewport_document, &budget,
                         legacy_viewport_page,
                         strlen(legacy_viewport_page), 17)
          && document_mobile_viewport(&legacy_viewport_document, 480, 980,
                                      &viewport)
          && !viewport.declared && viewport.layout_width == 980
          && viewport.scale_numerator == 480
          && viewport.scale_denominator == 980);
    CHECK(document_parse(&mobile_doctype_document, &budget,
                         mobile_doctype_page,
                         strlen(mobile_doctype_page), 17)
          && document_mobile_viewport(&mobile_doctype_document, 480, 980,
                                      &viewport)
          && !viewport.declared && viewport.device_width
          && viewport.layout_width == 480
          && viewport.scale_numerator == 1
          && viewport.scale_denominator == 1);
    Stylesheet legacy_viewport_sheet;
    LayoutDocument legacy_viewport_layout;
    CHECK(stylesheet_build(&legacy_viewport_sheet, &budget,
                           &legacy_viewport_document, 480)
          && layout_build(&legacy_viewport_layout, &budget,
                          &legacy_viewport_document, &legacy_viewport_sheet,
                          NULL, NULL, 480)
          && legacy_viewport_layout.width == 480
          && legacy_viewport_layout.scroll_width >= 900);
    layout_destroy(&legacy_viewport_layout);
    stylesheet_destroy(&legacy_viewport_sheet);
    document_destroy(&legacy_viewport_document);
    document_destroy(&mobile_doctype_document);
    document_destroy(&numeric_viewport_document);
    document_destroy(&declared_viewport_document);

    puts("test: dual CSS and visual viewport integration");
    static const char dual_viewport_page[] =
        "<!doctype html><style>body{margin:0;background:#ffffff}"
        "#target{display:block;margin-left:700px;margin-top:40px;width:100px;"
        "height:40px;background:#aa0000}"
        "@media (min-width:900px){#target{background:#0000aa}}"
        "#vh-probe{display:block;height:50vh;width:11px}"
        "@media (min-height:500px){#vh-probe{width:33px}}"
        "#fixed{position:fixed;left:0;bottom:0;width:980px;height:20px;"
        "background:#00aa00}#tail{height:1200px}</style><body>"
        "<a id=target href=/scaled>scaled target</a><div id=vh-probe></div>"
        "<div id=tail></div>"
        "<div id=fixed></div><script>globalThis.pocSummary=[innerWidth,"
        "innerHeight,screen.width,screen.height,visualViewport.width,"
        "visualViewport.height,visualViewport.scale.toFixed(6),"
        "document.documentElement.clientWidth,"
        "document.documentElement.clientHeight,"
        "matchMedia('(min-width:900px)').matches,"
        "matchMedia('(min-height:500px)').matches].join(':')</script></body>";
    NavigationSession dual_navigation;
    CHECK(navigation_init(&dual_navigation, &budget, 2));
    /* This tests viewport semantics, not the bootstrap's minimum heap.
       Leave room for lifecycle events in the expanded platform surface. */
    navigation_enable_scripts(&dual_navigation, 3 * MIB, 1000);
    uint64_t dual_generation = navigation_begin(&dual_navigation);
    bool dual_committed = navigation_commit_html(
              &dual_navigation, dual_generation,
              "https://viewport.test/", dual_viewport_page,
              strlen(dual_viewport_page), 480, NULL, NULL, true);
    if (!dual_committed || strcmp(dual_navigation.page.script_result.summary,
            "980:556:480:272:980:556:0.489796:980:556:true:true") != 0)
        fprintf(stderr, "dual viewport committed=%d width=%d height=%d summary=%s error=%s navigation=%s budget=%zu/%zu failures=%zu\n",
            dual_committed, dual_navigation.page.layout.width,
            dual_navigation.page.layout.viewport.css_height,
            dual_navigation.page.script_result.summary,
            dual_navigation.page.script_result.error, dual_navigation.last_error,
            budget.current, budget.limit, budget.failure_count);
    CHECK(dual_committed && dual_navigation.page.layout.width == 980
          && dual_navigation.page.layout.viewport.css_height == 556
          && dual_navigation.page.layout.viewport.device_width == 480
          && dual_navigation.page.layout.viewport.device_height == 272
          && dual_navigation.page.layout.viewport.scale_numerator == 480
          && dual_navigation.page.layout.viewport.scale_denominator == 980
          && strcmp(dual_navigation.page.script_result.summary,
                    "980:556:480:272:980:556:0.489796:980:556:true:true")
             == 0
          && dual_navigation.page.layout.link_count == 1);
    lxb_dom_node_t *dual_vh_node = find_id(
        lxb_dom_interface_node(dual_navigation.page.document.html),
        "vh-probe");
    const LayoutNodeBox *dual_vh_box = layout_box_for_node(
        &dual_navigation.page.layout, dual_vh_node);
    CHECK(dual_vh_box != NULL && dual_vh_box->height == 278
          && dual_vh_box->width == 33);
    TileCache dual_cache;
    uint16_t *dual_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*dual_frame));
    CHECK(dual_frame != NULL
          && tile_cache_init(&dual_cache, &budget,
                             &dual_navigation.page.layout, 8)
          && dual_cache.owns_visual_layout
          && dual_cache.layout == &dual_cache.visual_layout
          && dual_cache.layout->width == 480
          && dual_cache.layout->viewport.css_height == 272
          && tile_cache_set_frame(&dual_cache, dual_frame, 480u * 272u)
          && tile_cache_render_frame(&dual_cache, 0, 480, 272, NULL));
    const LinkRegion *dual_visual_link = &dual_cache.layout->links[0];
    CHECK(dual_visual_link->x == layout_css_to_visual(
              &dual_navigation.page.layout,
              dual_navigation.page.layout.links[0].x)
          && dual_frame[(size_t) (dual_visual_link->y
                                  + dual_visual_link->height - 3) * 480u
                        + (size_t) (dual_visual_link->x
                                   + dual_visual_link->width - 3)]
             == test_rgb565(0x0000aa)
          && dual_frame[271u * 480u + 10u] == test_rgb565(0x00aa00));
    BrowserController dual_controller;
    CHECK(controller_init(&dual_controller, &dual_navigation)
          && dual_controller.viewport_height == 556
          && controller_focus_at(
              &dual_controller, dual_visual_link->x + 2,
              dual_visual_link->y + 2)
          && dual_controller.focus_kind == CONTROLLER_FOCUS_LINK);
    int dual_scroll_delta = layout_visual_to_css(
        &dual_navigation.page.layout, 100);
    CHECK(controller_scroll_by(&dual_controller, 100, 272)
          && navigation_current(&dual_navigation)->scroll_y
             == dual_scroll_delta
          && tile_cache_render_frame(
              &dual_cache, navigation_current(&dual_navigation)->scroll_y,
              480, 272, NULL)
          && dual_frame[271u * 480u + 10u] == test_rgb565(0x00aa00)
          && controller_scroll_to_bottom(&dual_controller, 272)
          && navigation_current(&dual_navigation)->scroll_y
             == dual_navigation.page.layout.height - 556);
    const LayoutDocument *dual_cached_layout = dual_cache.layout;
    const LayoutDocument *dual_cached_source = dual_cache.source_layout;
    size_t dual_invalidations = dual_cache.invalidations;
    size_t dual_budget_limit = budget.limit;
    size_t dual_failures = budget.failure_count;
    budget.limit = budget.current;
    CHECK(!tile_cache_replace_layout(&dual_cache,
                                     &dual_navigation.page.layout)
          && dual_cache.layout == dual_cached_layout
          && dual_cache.source_layout == dual_cached_source
          && dual_cache.invalidations == dual_invalidations
          && budget.failure_count > dual_failures);
    budget.limit = dual_budget_limit;
    CHECK(tile_cache_render_frame(
        &dual_cache, navigation_current(&dual_navigation)->scroll_y,
        480, 272, NULL));
    tile_cache_destroy(&dual_cache);
    budget_free(&budget, dual_frame);
    navigation_destroy(&dual_navigation);
    CHECK(budget.current == 0);

    CHECK(fetch_resolve_url("https://example.com/a/b?old=1", "?new=2",
                            resolved, sizeof(resolved)));
    CHECK(strcmp(resolved, "https://example.com/a/b?new=2") == 0);
    size_t scheduler_baseline = budget.current;
    FetchScheduler *empty_scheduler = fetch_scheduler_create(
        &budget, 4, 2 * MIB);
    CHECK(empty_scheduler != NULL
          && fetch_scheduler_pending(empty_scheduler) == 0);
    FetchRequest scheduled_request = {.method = "GET",
                                      .allow_http_errors = true};
    size_t scheduler_owned_baseline = budget.current;
    FetchResult *rejected_heap_result = fetch_result_create(&budget);
    CHECK(rejected_heap_result != NULL
          && !fetch_scheduler_request(
                 empty_scheduler, "https://oversized.invalid/",
                 &scheduled_request, 3 * MIB, 100,
                 rejected_heap_result)
          && rejected_heap_result->budget == &budget);
    fetch_result_free(rejected_heap_result);
    CHECK(budget.current == scheduler_owned_baseline);
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    uint64_t injected_scheduled_id = fetch_scheduler_enqueue(
        empty_scheduler, "https://injected.invalid/", &scheduled_request,
        1024, 100);
    bool injected_scheduled_success = true;
    FetchResult injected_scheduled_result = {0};
    CHECK(injected_scheduled_id != 0
          && fetch_scheduler_pending(empty_scheduler) == 0
          && fetch_scheduler_take(empty_scheduler, injected_scheduled_id,
                                  &injected_scheduled_success,
                                  &injected_scheduled_result)
          && !injected_scheduled_success
          && strcmp(injected_scheduled_result.error,
                    "injected TLS failure") == 0);
    fetch_result_destroy(&injected_scheduled_result);
    uint64_t scheduled_ids[4];
    for (size_t i = 0; i < 4; i++) {
        scheduled_ids[i] = fetch_scheduler_enqueue(
            empty_scheduler, "https://example.invalid/api",
            &scheduled_request, 512u * 1024u, 5000);
        CHECK(scheduled_ids[i] != 0);
    }
    CHECK(fetch_scheduler_pending(empty_scheduler) == 4
          && fetch_scheduler_enqueue(
              empty_scheduler, "https://example.invalid/api",
              &scheduled_request, 512u * 1024u, 5000) == 0);
    CHECK(fetch_scheduler_cancel(empty_scheduler, scheduled_ids[1],
                                 "request aborted")
          && fetch_scheduler_pending(empty_scheduler) == 3);
    bool cancelled_success = true;
    FetchResult cancelled_result = {0};
    CHECK(fetch_scheduler_take(empty_scheduler, scheduled_ids[1],
                               &cancelled_success, &cancelled_result)
          && !cancelled_success
          && strcmp(cancelled_result.error, "request aborted") == 0);
    fetch_result_destroy(&cancelled_result);
    CHECK(!fetch_scheduler_cancel(empty_scheduler, scheduled_ids[1],
                                  "duplicate cancellation"));
    fetch_scheduler_destroy(empty_scheduler);
    CHECK(budget.current == scheduler_baseline);

    PocDocument document;
    puts("test: document");
    CHECK(document_parse(&document, &budget, page, strlen(page), 17));
    CHECK(document.node_count > 8 && document.body_text == NULL
          && document.body_text_length == 0);
    CHECK(strcmp(document.title, "Test") == 0);
    const char *materialized_body = document_body_text(&document);
    CHECK(materialized_body != NULL
          && materialized_body == document_body_text(&document)
          && document.body_text_length == strlen(materialized_body)
          && strstr(materialized_body, "still parses") != NULL);

    /* A delayed native mutation must not turn stale aggregate counts into an
       unsafe body-text allocation. The materializer bounds its first pass,
       refreshes the live DOM metadata, and retries exactly once. */
    static const char stale_page[] =
        "<!doctype html><title>Stale body stats</title><body>tiny</body>";
    static const lxb_char_t stale_tag[] = "p";
    static const lxb_char_t stale_text[] =
        "body text added after stale metadata must be materialized safely";
    PocDocument stale_document = {0};
    CHECK(document_parse(&stale_document, &budget, stale_page,
                         sizeof(stale_page) - 1, 11));
    size_t stale_text_bytes = stale_document.text_bytes;
    BudgetAllocationOwner stale_owner =
        document_allocation_owner_enter(&stale_document);
    lxb_dom_element_t *stale_element = lxb_dom_document_create_element(
        &stale_document.html->dom_document, stale_tag,
        sizeof(stale_tag) - 1, NULL);
    lxb_dom_text_t *stale_text_node = lxb_dom_document_create_text_node(
        &stale_document.html->dom_document, stale_text,
        sizeof(stale_text) - 1);
    lxb_dom_node_t *stale_body = document_body_node(&stale_document);
    bool stale_mutated = stale_element != NULL && stale_text_node != NULL
        && stale_body != NULL
        && lxb_dom_node_append_child(
               lxb_dom_interface_node(stale_element),
               lxb_dom_interface_node(stale_text_node))
               == LXB_DOM_EXCEPTION_OK
        && lxb_dom_node_append_child(
               stale_body, lxb_dom_interface_node(stale_element))
               == LXB_DOM_EXCEPTION_OK;
    document_allocation_owner_leave(&stale_document, stale_owner);
    const char *recovered_body = stale_mutated
        ? document_body_text(&stale_document) : NULL;
    CHECK(recovered_body != NULL
          && strstr(recovered_body, (const char *) stale_text) != NULL
          && stale_document.text_bytes > stale_text_bytes
          && stale_document.body_text_length == strlen(recovered_body));
    document_destroy(&stale_document);

    puts("test: loading-only client shells degrade to metadata summaries");
    static const char shell_page[] =
        "<!doctype html><title>Account</title>"
        "<meta name=description content='Connect with friends and share "
        "updates from this service.'><body><main>Account Loading...</main>"
        "<script>window.applicationBootstrap={large:true}</script></body>";
    PocDocument shell_document = {0};
    CHECK(document_parse(&shell_document, &budget, shell_page,
                         sizeof(shell_page) - 1u, 17)
          && document_install_static_shell_fallback(&shell_document, NULL, NULL));
    const char *shell_body = document_body_text(&shell_document);
    CHECK(shell_body != NULL
          && strstr(shell_body, "Connect with friends") != NULL
          && strstr(shell_body, "published summary") != NULL
          && !document_install_static_shell_fallback(&shell_document, NULL, NULL));
    document_destroy(&shell_document);

    puts("test: failed script shells expose bounded authored noscript fallback");
    static const char noscript_shell_page[] =
        "<!doctype html><body><div id=challenge></div><script>start()</script>"
        "<noscript><h1>JavaScript is unavailable</h1>"
        "<p>Reload after checking the connection.</p></noscript></body>";
    DocumentParser noscript_parser = {0};
    PocDocument noscript_shell_document = {0};
    CHECK(document_parser_begin(&noscript_parser, &budget));
    CHECK(document_parser_set_scripting(&noscript_parser, true));
    CHECK(document_parser_feed(&noscript_parser, noscript_shell_page,
                               sizeof(noscript_shell_page) - 1u));
    CHECK(document_parser_finish(&noscript_parser,
                                 &noscript_shell_document));
    const char *noscript_raw = document_body_text(&noscript_shell_document);
    CHECK(noscript_raw != NULL && strstr(noscript_raw, "<h1>") != NULL
          && document_install_static_shell_fallback(&noscript_shell_document, NULL, NULL));
    const char *noscript_fallback = document_body_text(
        &noscript_shell_document);
    CHECK(noscript_fallback != NULL
          && strstr(noscript_fallback, "JavaScript is unavailable") != NULL
          && strstr(noscript_fallback, "<h1>") == NULL);
    document_destroy(&noscript_shell_document);

    puts("test: empty hydration roots retain chrome and gain metadata");
    static const char empty_shell_page[] =
        "<!doctype html><title>Cloud tools</title>"
        "<meta name=description content='Use your files and tools from the web.'>"
        "<meta property='og:image' content='https://assets.test/preview.png'>"
        "<body><header>Cloud</header><div id=root><div class=viewport>"
        "<div class=root-component></div></div></div>"
        "<script src='/large-client.js'></script></body>";
    PocDocument empty_shell_document = {0};
    CHECK(document_parse(&empty_shell_document, &budget, empty_shell_page,
                         sizeof(empty_shell_page) - 1u, 17)
          && document_install_static_shell_fallback(&empty_shell_document, NULL, NULL));
    const char *empty_shell_body = document_body_text(&empty_shell_document);
    lxb_dom_node_t *empty_shell_root = lxb_dom_interface_node(
        empty_shell_document.html);
    lxb_dom_node_t *empty_shell_preview = find_id(
        empty_shell_root, "tilefinch-static-preview");
    size_t empty_shell_src_length = 0;
    const char *empty_shell_src = empty_shell_preview == NULL ? NULL
        : document_attribute(empty_shell_preview, "src",
                             &empty_shell_src_length);
    CHECK(empty_shell_body != NULL
          && strstr(empty_shell_body, "Cloud") != NULL
          && strstr(empty_shell_body, "Use your files") != NULL
          && empty_shell_preview != NULL && empty_shell_src != NULL
          && empty_shell_src_length == strlen("https://assets.test/preview.png")
          && memcmp(empty_shell_src, "https://assets.test/preview.png",
                    empty_shell_src_length) == 0
          && !document_install_static_shell_fallback(&empty_shell_document, NULL, NULL));
    document_destroy(&empty_shell_document);

    static const char short_content_page[] =
        "<!doctype html><title>Ready</title>"
        "<meta name=description content='A complete, useful static page "
        "description.'><body><main>Welcome to the useful page.</main></body>";
    PocDocument short_content_document = {0};
    CHECK(document_parse(&short_content_document, &budget,
                         short_content_page,
                         sizeof(short_content_page) - 1u, 17)
          && !document_install_static_shell_fallback(&short_content_document, NULL, NULL));
    document_destroy(&short_content_document);

    puts("test: empty mobile hydration slots retain authored navigation");
    static const char static_navigation_page[] =
        "<!doctype html><body><header><div><noscript></noscript></div>"
        "<nav style='display:none'><a href='/features'><span>Features</span>"
        "</a><a href='/privacy'>Privacy</a><a href='/help'>Help</a>"
        "<a href='/download'>Download</a></nav></header><main>Ready</main>"
        "</body>";
    PocDocument static_navigation_document = {0};
    CHECK(document_parse(&static_navigation_document, &budget,
                         static_navigation_page,
                         sizeof(static_navigation_page) - 1u, 19)
          && document_install_static_shell_fallback(&static_navigation_document, NULL, NULL));
    const char *static_navigation_body =
        document_body_text(&static_navigation_document);
    CHECK(static_navigation_body != NULL
          && strstr(static_navigation_body, "Features") != NULL
          && strstr(static_navigation_body, "Privacy") != NULL
          && strstr(static_navigation_body, "Download") != NULL
          && !document_install_static_shell_fallback(&static_navigation_document, NULL, NULL));
    document_destroy(&static_navigation_document);

    puts("test: shed app shells recover a bounded authored top bar");
    static const char recovered_header_page[] =
        "<!doctype html><title>Audio service</title>"
        "<link rel=manifest href=/manifest.webmanifest>"
        "<meta property=og:site_name content='Audio Service'>"
        "<body><main><h1>Recent releases</h1></main>"
        "<nav aria-label='Primary'><a href=/home aria-label=Home>"
        "<svg></svg></a><a href=/search title=Search><svg></svg></a>"
        "<a href=/library><img alt=Library></a></nav></body>";
    PocDocument recovered_header_document = {0};
    CHECK(document_parse(&recovered_header_document, &budget,
                         recovered_header_page,
                         sizeof(recovered_header_page) - 1u, 19)
          && document_install_static_shell_fallback(&recovered_header_document, NULL, NULL));
    const char *recovered_header_body = document_body_text(
        &recovered_header_document);
    lxb_dom_node_t *recovered_header_body_node = document_body_node(
        &recovered_header_document);
    CHECK(recovered_header_body != NULL
          && recovered_header_body_node != NULL
          && recovered_header_body_node->first_child != NULL
          && strcmp(document_element_name(
                        recovered_header_body_node->first_child, NULL),
                    "header") == 0
          && strstr(recovered_header_body, "Audio Service") != NULL
          && strstr(recovered_header_body, "Home") != NULL
          && strstr(recovered_header_body, "Search") != NULL
          && strstr(recovered_header_body, "Library") != NULL
          && !document_install_static_shell_fallback(&recovered_header_document, NULL, NULL));
    document_destroy(&recovered_header_document);

    static const char recovered_tab_bar_page[] =
        "<!doctype html><title>Media Player</title>"
        "<meta property=og:site_name content='Media Player'>"
        "<body><main><h1>Recent releases</h1></main>"
        "<div data-testid=bottom-tab-navigation><div>"
        "<a href=/'><svg></svg><span>Home</span></a>"
        "<a href=/search><svg></svg><span>Search</span></a>"
        "<a href=/'><svg></svg><span>Your Library</span></a>"
        "</div></div></body>";
    PocDocument recovered_tab_bar_document = {0};
    CHECK(document_parse(&recovered_tab_bar_document, &budget,
                         recovered_tab_bar_page,
                         sizeof(recovered_tab_bar_page) - 1u, 19)
          && document_install_static_shell_fallback(&recovered_tab_bar_document, NULL, NULL));
    const char *recovered_tab_bar_body = document_body_text(
        &recovered_tab_bar_document);
    CHECK(recovered_tab_bar_body != NULL
          && strstr(recovered_tab_bar_body, "Media Player") != NULL
          && strstr(recovered_tab_bar_body, "Home") != NULL
          && strstr(recovered_tab_bar_body, "Search") != NULL);
    document_destroy(&recovered_tab_bar_document);

    /* Navigation ahead of the main content is the page's own top bar, so a
       second one is not added above it. */
    static const char authored_top_bar_page[] =
        "<!doctype html><title>News</title>"
        "<meta property=og:site_name content='News'>"
        "<body><div><nav aria-label=Primary><a href=/access>Access</a>"
        "<a href=/><svg></svg></a></nav></div>"
        "<main><h1>Today</h1><nav><a href=/one>One</a><a href=/two>Two</a>"
        "</nav></main></body>";
    PocDocument authored_top_bar_document = {0};
    CHECK(document_parse(&authored_top_bar_document, &budget,
                         authored_top_bar_page,
                         sizeof(authored_top_bar_page) - 1u, 19)
          && !document_install_static_shell_fallback(
              &authored_top_bar_document, NULL, NULL));
    document_destroy(&authored_top_bar_document);

    static const char ordinary_navigation_page[] =
        "<!doctype html><title>Article</title><body><main><h1>Article</h1>"
        "<p>Useful authored content stays unchanged.</p></main>"
        "<nav><a href=/one>One</a><a href=/two>Two</a>"
        "<a href=/three>Three</a></nav></body>";
    PocDocument ordinary_navigation_document = {0};
    CHECK(document_parse(&ordinary_navigation_document, &budget,
                         ordinary_navigation_page,
                         sizeof(ordinary_navigation_page) - 1u, 19)
          && !document_install_static_shell_fallback(&ordinary_navigation_document, NULL, NULL));
    document_destroy(&ordinary_navigation_document);

    puts("test: cooperative layout work boundaries and cancellation");
    char cooperative_page[16384] =
        "<!doctype html><style>";
    size_t cooperative_length = strlen(cooperative_page);
    for (size_t i = 0; i < 32; i++) {
        int written = snprintf(
            cooperative_page + cooperative_length,
            sizeof(cooperative_page) - cooperative_length,
            "body main div{color:#%06zx}", i + 1u);
        CHECK(written > 0
              && (size_t) written
                 < sizeof(cooperative_page) - cooperative_length);
        cooperative_length += (size_t) written;
    }
    static const char cooperative_body[] = "</style><body><main>";
    CHECK(cooperative_length + sizeof(cooperative_body)
          < sizeof(cooperative_page));
    memcpy(cooperative_page + cooperative_length, cooperative_body,
           sizeof(cooperative_body));
    cooperative_length += sizeof(cooperative_body) - 1;
    for (size_t i = 0; i < 192; i++) {
        int written = snprintf(
            cooperative_page + cooperative_length,
            sizeof(cooperative_page) - cooperative_length,
            "<div>%zu</div>", i);
        CHECK(written > 0
              && (size_t) written
                 < sizeof(cooperative_page) - cooperative_length);
        cooperative_length += (size_t) written;
    }
    CHECK(cooperative_length + sizeof("</main></body>")
          < sizeof(cooperative_page));
    memcpy(cooperative_page + cooperative_length, "</main></body>",
           sizeof("</main></body>"));
    cooperative_length += sizeof("</main></body>") - 1;
    PocDocument cooperative_document;
    Stylesheet cooperative_sheet;
    CHECK(document_parse(&cooperative_document, &budget, cooperative_page,
                         cooperative_length, 31)
          && stylesheet_build(&cooperative_sheet, &budget,
                              &cooperative_document, 480));
    size_t cooperative_baseline = budget.current;
    LayoutCooperateProbe cooperate_probe = {0};
    /* Layout also yields once a slice has run 8 ms. With the real clock a
       loaded host adds time-driven yields, including layout-prepare yields
       the probe deliberately does not count, so yields and calls drifted
       apart (205 vs 204). A frozen clock leaves only the work quotas this
       check is about. */
    TilefinchPlatformServices cooperate_services = {
        .context = &cooperate_probe,
        .monotonic_time_ns = test_frozen_clock_ns,
        .cooperate = test_layout_cooperate
    };
    CHECK(setenv("TILEFINCH_SELECTOR_COOPERATE_VISITS", "64", 1) == 0);
    tilefinch_platform_set_services(&cooperate_services);
    LayoutDocument cooperative_layout;
    bool cooperative_ok = layout_build(
        &cooperative_layout, &budget, &cooperative_document,
        &cooperative_sheet, NULL, NULL, 480);
    if (!cooperative_ok || cooperate_probe.calls < 1
        || cooperate_probe.style_calls < 1
        || cooperate_probe.index_calls < 1
        || cooperative_layout.cooperative_yields != cooperate_probe.calls
        || cooperative_layout.layout_work_units < 192
        || cooperative_layout.max_work_slice_units > 4096) {
        fprintf(stderr,
                "cooperative layout: ok=%d calls=%zu style=%zu index=%zu "
                "yields=%zu work=%zu "
                "max-work=%zu\n",
                cooperative_ok, cooperate_probe.calls,
                cooperate_probe.style_calls,
                cooperate_probe.index_calls,
                cooperative_layout.cooperative_yields,
                cooperative_layout.layout_work_units,
                cooperative_layout.max_work_slice_units);
    }
    CHECK(cooperative_ok
          && cooperate_probe.calls >= 1
          && cooperate_probe.style_calls >= 1
          && cooperate_probe.index_calls >= 1
          && cooperative_layout.cooperative_yields == cooperate_probe.calls
          && cooperative_layout.layout_work_units >= 192
          /* Tree work yields every 16 nodes; the linear radix/index phases
           * use a separately calibrated 4096-entry batch. Work-unit counts
           * are phase-relative, while elapsed slice telemetry is comparable
           * across phases. */
          && cooperative_layout.max_work_slice_units <= 4096);
    layout_destroy(&cooperative_layout);
    /* The first selector-rich build may populate retained stylesheet
       indexes. Cancellation checks compare against that warmed baseline. */
    cooperative_baseline = budget.current;
    cooperate_probe = (LayoutCooperateProbe) {.cancel_index_at = 1};
    CHECK(!layout_build(&cooperative_layout, &budget, &cooperative_document,
                        &cooperative_sheet, NULL, NULL, 480)
          && cooperate_probe.index_calls == 1
          && cooperative_layout.budget == NULL
          && budget.current == cooperative_baseline);
    cooperate_probe = (LayoutCooperateProbe) {.cancel_at = 1};
    CHECK(!layout_build(&cooperative_layout, &budget, &cooperative_document,
                        &cooperative_sheet, NULL, NULL, 480)
          && cooperate_probe.calls == 1 && cooperative_layout.budget == NULL
          && budget.current == cooperative_baseline);
    cooperate_probe = (LayoutCooperateProbe) {.cancel_style_at = 1};
    CHECK(!layout_build(&cooperative_layout, &budget, &cooperative_document,
                        &cooperative_sheet, NULL, NULL, 480)
          && cooperate_probe.style_calls == 1
          && cooperative_layout.budget == NULL
          && budget.current == cooperative_baseline);
    tilefinch_platform_set_services(NULL);
    CHECK(unsetenv("TILEFINCH_SELECTOR_COOPERATE_VISITS") == 0);

    puts("test: transactional layout allocation-failure sweep");
    size_t injected_layout_failures = 0;
    size_t uninjected_layout_builds = 0;
    for (size_t fail_after = 0; fail_after < 96; fail_after++) {
        size_t injected_before_layout = budget.injected_failure_count;
        budget_inject_failure_after(&budget, fail_after);
        bool allocation_layout_ok = layout_build(
            &cooperative_layout, &budget, &cooperative_document,
            &cooperative_sheet, NULL, NULL, 480);
        bool injected = budget.injected_failure_count
                        != injected_before_layout;
        budget_clear_failure_injection(&budget);
        if (allocation_layout_ok) layout_destroy(&cooperative_layout);
        CHECK(budget.current == cooperative_baseline);
        if (injected) {
            injected_layout_failures++;
            uninjected_layout_builds = 0;
        } else if (++uninjected_layout_builds == 2) {
            break;
        }
    }
    CHECK(injected_layout_failures >= 8 && uninjected_layout_builds == 2);
    stylesheet_destroy(&cooperative_sheet);
    document_destroy(&cooperative_document);

    Stylesheet sheet;
