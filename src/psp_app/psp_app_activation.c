/* Page activation for the PSP frontend: a Cross (or Enter) press resolved
 * into the page's ControllerAction, and that action routed to media, an
 * internal or local destination, a download or a navigation. Split out of
 * psp_app_dispatch_heavy_action along its two halves (F-R7) so the routing
 * decision can grow host coverage without the resolution's PSP-only
 * cooperate and text-entry machinery.
 */
#include "psp_app_validation.h"
#include "tilefinch/media_failure_message.h"

/* Resolves the press. Returns false when it was consumed without an
   action to route (a status was shown, focus moved or text entry ran). */
__attribute__((noinline))
bool psp_app_activate_page(
    PspApp *app, PspAppFrameState *frame, bool enter_only,
    const uint16_t *engine_frame, PspPageActivation *activation)
{
    TilefinchAction *action = &activation->action;
    action->form_not_sent = false;
    action->page_scripts_stopped = false;
    bool activated = false;
    bool preview = tilefinch_view_work(app->browser->view, TILEFINCH_WORK_LOADING);
    if (preview) {
        if (enter_only) return false;
        /* X on the loading page: a web link leaves it at once; a
           control or a same-page link acts once it has loaded. */
        TilefinchPreviewAction outcome =
            tilefinch_view_activate_preview(
                app->browser->view, frame->preview_pointer,
                frame->preview_pointer_x, frame->preview_pointer_y,
                action);
        if (outcome == TILEFINCH_PREVIEW_DEFERRED) {
            psp_ui_show_status(&app->process->presentation.ui,
                               "OPENS WHEN THE PAGE LOADS", 120);
            return false;
        }
        if (outcome != TILEFINCH_PREVIEW_NAVIGATE) return false;
        (void)tilefinch_view_stop_navigation(
            app->browser->view, "superseded by a link on the loading page");
        psp_navigation_cooperate_end("preview-link");
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        activated = true;
    }
    size_t activations_before = 0;
    if (!preview) {
        TilefinchPressResult press = tilefinch_view_prepare_press(app->browser->view);
        if (press == TILEFINCH_PRESS_UNAVAILABLE) {
            psp_ui_show_status(&app->process->presentation.ui, "PAGE CONTROLS UNAVAILABLE",
                               180);
            return false;
        }
        if (press == TILEFINCH_PRESS_RESTORED || press == TILEFINCH_PRESS_FOCUSED)
            frame->page_dirty = true;
        if (press == TILEFINCH_PRESS_FOCUSED || press == TILEFINCH_PRESS_UNFOCUSED)
            return false;
        TilefinchField text_info;
        bool focused_text = tilefinch_view_field(app->browser->view,
                                                  TILEFINCH_FIELD_CURRENT, &text_info);
        if (enter_only && (!focused_text || text_info.multiline)) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "ENTER IS NOT AVAILABLE HERE", 120);
            return false;
        }
        bool submit_after_edit = false;
        if (focused_text && !enter_only) {
            if (frame->pointer_activation
                && !tilefinch_view_field(app->browser->view, TILEFINCH_FIELD_POINTER, NULL)) {
                psp_ui_show_status(
                    &app->process->presentation.ui, "FIELD IS NO LONGER AVAILABLE", 120);
                return false;
            }
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            if (psp_replace_focused_text(
                    app->browser->view, engine_frame, &app->process->presentation.ui, &app->process->text_input,
                    false, &submit_after_edit)) {
                frame->page_dirty = true;
                (void) psp_engine_views_refresh(app->views, app->browser->view);
            }
            app->interactive->previous_buttons = 0;
            if (!submit_after_edit) return false;
        }
        TilefinchActivationStamp stamp = tilefinch_view_activation_stamp(app->browser->view);
        activations_before = stamp.attempts;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        uint64_t activation_started_us = sceKernelGetSystemTimeWide();
#endif
        /* Author activation can synchronously relayout. Keep only the
           last completed framebuffer visible at owner-thread safe
           points, and retain presses for replay after this transaction. */
        bool activation_scope = !psp_navigation_cooperate_active()
            && engine_frame != NULL
            && !app->process->presentation.ui.page_gamepad_capture;
        if (activation_scope)
            psp_runtime_cooperate_begin(
                &app->process->presentation.ui, engine_frame,
                &app->interactive->toolbar_input);
        activated = tilefinch_view_activate_action(app->browser->view, action);
        uint32_t activation_buttons = 0;
        if (activation_scope
            && psp_runtime_cooperate_end(&activation_buttons))
            app->interactive->previous_buttons =
                psp_ui_buttons(activation_buttons);
        /* An activation that relaid out a page over a live canvas
           (a menu screen switch) is composed later in this
           iteration; running the animation callbacks first would
           only delay it. They run next iteration, as after a focus
           move (never two iterations in a row). */
        if (activated && frame->canvas_live
            && !frame->runtime_deferred
            && tilefinch_view_activation_stamp(app->browser->view).relayouts != stamp.relayouts)
            frame->defer_runtime = true;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        psp_vprobe_activation(app->browser->view, activation_started_us,
                              stamp.relayouts, activated, action);
#endif
        /* The press can land on something that focuses a text field
           rather than on the field itself: a <label> laid over it
           (ChatGPT's composer), or a control whose handler calls
           focus(). A phone opens its keyboard for that focus, so
           open text entry here too; otherwise the first press looked
           like it did nothing and only a second one typed. */
        if (activated && !focused_text && !enter_only
            && action->type == CONTROLLER_ACTION_CONTROL) {
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            if (tilefinch_view_field(app->browser->view, TILEFINCH_FIELD_SCRIPT, NULL)) {
                /* No activation follows this keyboard, so it does not
                   submit (NULL: Done keeps "START ENTER"). */
                if (psp_replace_focused_text(
                        app->browser->view, engine_frame,
                        &app->process->presentation.ui,
                        &app->process->text_input, false, NULL)) {
                    frame->page_dirty = true;
                    (void) psp_engine_views_refresh(
                        app->views, app->browser->view);
                }
                app->interactive->previous_buttons = 0;
                return false;
            }
            /* The handler may focus the field a task or a module
               load later; keep watching while the press's user
               activation lasts (5 s, as in Chromium). */
            app->interactive->script_text_focus_deadline_us =
                (uint64_t) sceKernelGetSystemTimeWide()
                + UINT64_C(5000000);
        }
    }
    activation->activated = activated;
    activation->preview = preview;
    activation->activations_before = activations_before;
    return true;
}

/* Routes a resolved page action. */
__attribute__((noinline))
void psp_app_route_controller_action(
    PspApp *app, PspAppFrameState *frame, const uint16_t *engine_frame,
    TilefinchAction *action)
{
    TilefinchSettings *profile = app->browser->profile;
    TilefinchView *tabs = app->browser->view;
    TilefinchActionInfo native = tilefinch_action_info(action);
    bool navigates = native.navigates;
    if (action->type == CONTROLLER_ACTION_NAVIGATE
        && psp_app_view_screenshot(app, action->url)) {
        frame->page_dirty = true;
        return;
    }
    if (native.media) {
        if (native.protected_media) {
            char notice[PSP_UI_STATUS_CAPACITY];
            snprintf(notice, sizeof(notice), "%s\n%s",
                     media_failure_headline(MEDIA_FAILURE_COPY_PROTECTED),
                     media_failure_detail_text(MEDIA_FAILURE_DETAIL_DRM));
            psp_ui_show_status_ms(&app->process->presentation.ui, notice, 4500u);
            return;
        }
        if (tilefinch_view_in_portal(app->browser->view)) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "MEDIA IS DISABLED DURING WI-FI SIGN-IN", 180);
            return;
        }
        if (action->media_kind == MEDIA_DISCOVERY_WEBM) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "VIDEO FORMAT COMING SOON", 180);
            return;
        }
        if (action->media_audio_only
            && action->media_kind == MEDIA_DISCOVERY_HLS) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "AUDIO HLS FORMAT COMING SOON", 180);
            return;
        }
        char entry_url[TILEFINCH_URL_CAPACITY];
        uint64_t document_id = tilefinch_view_document_entry(
            app->browser->view, entry_url, sizeof(entry_url));
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        if (!psp_action_network_ready(
                app, "GET", action->url, engine_frame))
            return;
#endif
        bool opened = document_id != 0
            && (action->media_audio_only
                ? psp_media_open_page_audio(
                      &app->browser->media, action->url, entry_url,
                      document_id,
                      action->media_node_handle, action->media_mode,
                      action->media_credentials,
                      tilefinch_media_policy(app->browser->media.access),
                      true, false)
                : psp_media_open_page_candidates(
                      &app->browser->media, action->url,
                      action->media_kind, action->body,
                      action->body_length, entry_url,
                      document_id,
                      action->media_node_handle, action->media_mode,
                      action->media_credentials,
                      tilefinch_media_policy(app->browser->media.access)));
        (void) tilefinch_media_publish(
            app->browser->media.access, document_id, action->media_node_handle,
            opened ? SCRIPT_MEDIA_STATE_LOADING
                   : SCRIPT_MEDIA_STATE_ERROR,
            0.0, 0.0);
        if (opened) {
            static TilefinchEntryText page_entry;
            (void) tilefinch_view_entry_text(app->browser->view, &page_entry);
            psp_media_set_page_metadata(
                &app->browser->media, action->media_title,
                page_entry.title);
        }
        if (!opened) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                action->media_audio_only
                    ? "AUDIO SOURCE COULD NOT OPEN"
                    : "VIDEO SOURCE COULD NOT OPEN", 180);
        }
        frame->page_dirty = true;
        return;
    }
    if (navigates && action->prefer_native_media
        && youtube_watch_url_supported(action->url)) {
        if (tilefinch_view_in_portal(app->browser->view)) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "MEDIA IS DISABLED DURING WI-FI SIGN-IN", 180);
            return;
        }
        char entry_url[TILEFINCH_URL_CAPACITY];
        uint64_t document_id = tilefinch_view_document_entry(
            app->browser->view, entry_url, sizeof(entry_url));
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        if (!psp_action_network_ready(
                app, "GET", action->url, engine_frame))
            return;
#endif
        /* The result document remains the rollback surface. Its
           optional thumbnails and script requests are no longer
           useful while the player owns the screen, and retiring
           them makes the resolver's first worker descriptor
           available immediately. */
        int youtube_quality = (int)
            tilefinch_settings_youtube_quality(profile);
        YoutubeResolveJob **prepared_resolver =
            document_id == 0 ? NULL
            : psp_youtube_preresolve_job_for_open(
                  &app->browser->youtube_preresolve,
                  action->url,
                  document_id,
                  youtube_quality, profile, frame->ui_sample_us);
        bool offered_prepared_resolver =
            prepared_resolver != NULL
            && *prepared_resolver != NULL;
        size_t queue_index; bool queue_all;
        bool playlist = document_id != 0
            && youtube_lite_route(entry_url) == YOUTUBE_LITE_ROUTE_PLAYLIST
            && youtube_lite_playlist_selection(action->url, &queue_index, &queue_all);
        bool opened = document_id != 0 && (playlist
            ? psp_media_open_playlist_route(&app->browser->media, action->url,
                entry_url, document_id)
            : psp_media_open_provider_route_prepared(
                &app->browser->media, action->url,
                document_id,
                prepared_resolver));
        if (opened && offered_prepared_resolver
            && prepared_resolver != NULL
            && *prepared_resolver == NULL) {
            psp_youtube_preresolve_note_taken(
                &app->browser->youtube_preresolve);
        }
        if (opened) {
            tilefinch_media_network(app->browser->media.access, "provider video selected");
            /* Reclaim only when the selected decoder cannot fit.
               Even then the loop presents the player before it
               spends one bounded reclaim phase per frame. */
            app->interactive->provider_handoff_reclaim_pump_us =
                0;
            size_t target = psp_media_startup_headroom_bytes(&app->browser->media);
            (void)tilefinch_view_prepare_reclaim(app->browser->view, target);
            /* Publish one complete native-player loading surface
               before resolver or decoder work may enter a
               cooperative scope. A prepared result can otherwise
               reach the first decoded frame in this same browser
               iteration, making the 565->8888 bridge expand the
               old page/partially cleared footer instead of the
               intended full loading UI. This costs one presented
               frame, never a network round trip; reclaim remains
               independently conditional below. */
            app->interactive->provider_handoff_present_pending =
                true;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            printf("tilefinch-provider-handoff: phase=armed "
                   "pressure=%d free=%zu target=%zu\n",
                   tilefinch_view_reclaim_pending(app->browser->view) ? 1 : 0,
                   budget_remaining(app->browser->budget),
                   target);
#endif
            psp_ui_set_loading(
                &app->process->presentation.ui, false, 0);
            frame->page_dirty = true;
            return;
        }
        /* A synchronous admission refusal falls through to the
           ordinary watch-page navigation. The visible Details
           action always takes that path directly. */
        action->prefer_native_media = false;
    }
    if (navigates
        && psp_internal_action_url(
               action->url, "address")) {
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        char destination[TILEFINCH_URL_CAPACITY] = {0};
        bool accepted = psp_request_omnibox(
            &app->process->text_input, engine_frame, &app->process->presentation.ui, profile,
            entry_url,
            false, true, QUICK_SEARCH_OFF,
            destination, sizeof(destination));
        app->interactive->previous_buttons = 0;
        if (!accepted) return;
        snprintf(
            action->url, sizeof(action->url), "%s",
            destination);
        snprintf(
            action->method, sizeof(action->method),
            "%s", "GET");
        controller_action_clear_body(action);
        action->content_type[0] = '\0';
    }
    /* `tilefinch://home` is the same destination spelled as an
       internal action, which only a page's own link can emit;
       it is not a URL any other navigation site can carry, so
       it stays local rather than widening the shared
       classifier. */
    PspLocalRoute action_route =
        psp_local_route_classify(action->url);
    if (navigates
        && (psp_internal_action_url(action->url, "home")
            || psp_local_route_open(
                   &action_route, PSP_ROUTE_ORIGIN_ACTIVATION)
                == PSP_LOCAL_OPEN_NATIVE_HOME)) {
        psp_text_input_before_navigation(&app->process->text_input);
        psp_show_native_home(app);
        return;
    }
    if (navigates
        && psp_internal_action_url(
               action->url, "retry")) {
        char entry_buffer[TILEFINCH_URL_CAPACITY];
        const char *entry_url = tilefinch_view_current_url(
            app->browser->view, entry_buffer, sizeof(entry_buffer));
        if (entry_url == NULL
            || entry_url[0] == '\0') {
            psp_ui_show_status(
                &app->process->presentation.ui, "Nothing to retry", 180);
            return;
        }
        snprintf(
            action->url, sizeof(action->url), "%s",
            entry_url);
        snprintf(
            action->method, sizeof(action->method),
            "%s", "GET");
        controller_action_clear_body(action);
        action->content_type[0] = '\0';
    }
    /* The retry action above may have replaced the URL. */
    action_route = psp_local_route_classify(action->url);
    if (navigates
        && psp_local_route_open(
               &action_route, PSP_ROUTE_ORIGIN_ACTIVATION)
            == PSP_LOCAL_OPEN_OFFLINE) {
        TilefinchEntryText source_entry;
        const char *source_entry_url =
            tilefinch_view_entry_text(app->browser->view, &source_entry)
            ? source_entry.url : NULL;
        bool youtube_save = strncmp(
                action->url,
                "https://tilefinch.local/offline/youtube?id=",
                strlen("https://tilefinch.local/offline/youtube?id="))
            == 0;
        bool library_root = strcmp(
                action->url,
                "https://tilefinch.local/offline") == 0;
        bool offline_source = source_entry_url != NULL
            && psp_offline_url(source_entry_url);
        bool trusted_source = library_root
            || offline_source
            || (youtube_save && source_entry_url != NULL
                && youtube_watch_url_supported(
                       source_entry_url));
        const char *stopping = trusted_source
            ? psp_offline_store_route_cancel_status(action->url) : NULL;
        bool zip_preview = stopping != NULL;
        if (zip_preview)
            psp_work_cooperate_begin(&app->process->presentation.ui, engine_frame,
                true, true, false, stopping, "zip-preview", NULL, NULL);
        PspOfflineRouteResult offline_result =
            trusted_source
            ? psp_offline_store_handle_url(
                  &app->browser->offline_store, profile,
                  action->url,
                  source_entry_url == NULL
                      ? NULL : source_entry.title,
                  true)
            : PSP_OFFLINE_ROUTE_ERROR;
        if (zip_preview)
            psp_navigation_cooperate_end_adopting_buttons(
                "zip-preview", &app->interactive->previous_buttons);
        const char *offline_toast = !trusted_source
            ? "OFFLINE SAVE LINK REFUSED"
            : psp_offline_store_route_toast(
                  &app->browser->offline_store, offline_result);
        if (offline_toast != NULL)
            psp_ui_show_status(&app->process->presentation.ui, offline_toast,
                               trusted_source ? 240 : 180);
        if (offline_result != PSP_OFFLINE_ROUTE_NONE) {
            app->process->presentation.ui.reader_mode = false;
            app->process->presentation.ui.basic_mode = false;
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            psp_sync_ui(&app->process->presentation.ui, app->browser->view, profile);
            if (offline_result == PSP_OFFLINE_ROUTE_ZIP_PREVIEW)
                psp_ui_show_zip_install(&app->process->presentation.ui,
                    zip_install_preview(app->browser->offline_store.zip_install));
            if (tilefinch_view_tab_list(tabs).count)
                (void) tilefinch_view_capture_tab(app->browser->view);
            psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
            frame->page_dirty = offline_result
                != PSP_OFFLINE_ROUTE_ERROR || frame->page_dirty;
            return;
        }
    }
    if (native.download) {
        psp_app_offer_file(app, frame, action->url,
                           "DOWNLOAD PREVIEW UNAVAILABLE");
        return;
    }
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    if (navigates && !action->feed_more && !psp_action_network_ready(
            app, action->method, action->url, engine_frame))
        return;
#endif
    if (navigates) {
        if (!tilefinch_view_begin_policy(app->browser->view, psp_app_basic_default(), action->url,
                                             action->method)) {
            psp_ui_show_status(
                &app->process->presentation.ui,
                "JAVASCRIPT POLICY UNAVAILABLE", 240);
            return;
        }
        bool reader_navigation =
            psp_reader_navigation_prepare(
                app->browser->view, &app->process->presentation.ui, profile,
                &app->interactive->reader_navigation,
                action->url);
        if (!reader_navigation) {
            psp_leave_reader_for_navigation(
                app->browser->view, &app->process->presentation.ui, profile,
                action->url);
        }
        psp_ui_set_loading(&app->process->presentation.ui, true, -1);
        PspUiState *ui = &app->process->presentation.ui;
        char title[sizeof(ui->video_details.title)], channel[sizeof(ui->video_details.channel)];
        if (!reader_navigation && engine_frame && ui->screen == PSP_UI_SCREEN_PAGE
            && tilefinch_view_video_summary(app->browser->view, action,
                title, sizeof(title), channel, sizeof(channel))) {
            psp_ui_show_video_details(ui, title, channel);
            bool shown = psp_present_internal(engine_frame, ui, false);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            uint64_t press = frame->replayed_press_us ? frame->replayed_press_us : frame->ui_sample_us;
            if (shown && press)
                printf("tilefinch-details-preview: press-to-present-us=%llu input-us=%llu\n",
                       (unsigned long long)(sceKernelGetSystemTimeWide() - press),
                       (unsigned long long)press);
#else
            (void)shown;
#endif
        } else if (reader_navigation)
            psp_ui_show_status(&app->process->presentation.ui,
                               "LOADING READER PAGE", 300);
        else if (!action->feed_more)
            psp_ui_show_loading_status(&app->process->presentation.ui,
                                       TILEFINCH_NAVIGATION_PHASE_CONNECTING,
                                       120);
        psp_navigation_cooperate_begin(
            &app->process->presentation.ui, engine_frame, app->browser->view);
        psp_text_input_before_navigation(&app->process->text_input);
    }
    bool action_ok = action->type
            == CONTROLLER_ACTION_NONE
        || tilefinch_view_run_action(app->browser->view, action);
    if (action_ok) {
        if (navigates) {
            app->interactive->navigation_job_started_us =
                (uint64_t) sceKernelGetSystemTimeWide();
        } else {
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            frame->page_dirty = true;
        }
    } else {
        bool stayed = navigates && tilefinch_view_load_outcome(app->browser->view).reason
            == TILEFINCH_DIAGNOSTIC_CANCELLED;
        if (navigates) {
            tilefinch_view_abandon_policy(app->browser->view, psp_app_basic_default());
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            char incumbent_buffer[TILEFINCH_URL_CAPACITY];
            const char *incumbent_url = tilefinch_view_current_url(
                app->browser->view, incumbent_buffer, sizeof(incumbent_buffer));
            psp_reader_navigation_finish(
                app->browser->view, &app->process->presentation.ui, profile,
                &app->interactive->reader_navigation,
                incumbent_url,
                false);
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            if (!stayed) {
                (void) psp_write_failure_report(
                    "navigation-action-start",
                    tilefinch_view_error(app->browser->view),
                    action->url, 0, 0);
                psp_report_job_failure(
                    "navigation-action-start",
                    "interactive-action-start-failed",
                    -1, 0,
                    tilefinch_view_error(app->browser->view));
            }
            psp_navigation_cooperate_end(
                "interactive-action-start-failed");
            psp_ui_set_loading(
                &app->process->presentation.ui, false, 0);
        }
        psp_ui_show_status(
            &app->process->presentation.ui, stayed ? "CANCELLED" : tilefinch_view_error(app->browser->view), 300);
    }
}

/* The embed hop (browser_engine.h): Play's player-page navigation went
   through the ordinary route above; while it lasts, the loop polls here
   once per frame. The first own stream opens as a page video at once;
   closing that player, nothing playable in time, or a stream that answers
   it is offline or not available, goes Back. */
__attribute__((noinline))
void psp_app_embed_hop_tick(PspApp *app, PspAppFrameState *frame)
{
    TilefinchAction action;
    TilefinchEmbedTransition transition = tilefinch_view_embed_step(
        app->browser->view, app->browser->media.ui.visible,
        app->browser->media.ui.failed ? app->browser->media.ui.status : NULL, &action);
    if (transition == TILEFINCH_EMBED_PLAY) {
        psp_app_route_controller_action(app, frame, app->views->frame, &action);
        return;
    }
    if (transition == TILEFINCH_EMBED_TIMEOUT) {
        psp_ui_show_status(&app->process->presentation.ui, "NO PLAYABLE VIDEO FOUND", 240);
    } else if (transition == TILEFINCH_EMBED_OFFLINE) {
        psp_media_close(&app->browser->media);
        psp_ui_show_status(&app->process->presentation.ui,
                           "STREAM OFFLINE OR NOT AVAILABLE", 240);
    }
    if (transition != TILEFINCH_EMBED_IDLE) {
        PspUiIntent intent = {.action = PSP_UI_ACTION_BACK};
        psp_app_dispatch_action(app, frame, &intent);
    }
}

#include "psp_app_page_press.inc"
