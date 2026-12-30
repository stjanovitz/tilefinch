/* Child frames and event dispatch: cross-frame messages, <iframe>
   discovery, fetch, presentation and retirement, and events into the
   page and its frames (events.inc). Part of the navigation owner
   (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"
#include "navigation/navigation_probes.h"

#include "data_url.h"
#include "tilefinch/security_gate.h"
#include "tilefinch_test_faults.h"

static bool navigation_refresh_frame_presentation(
    NavigationSession *session, NavigationFrame *frame);

/* Child frames: cross-frame message queueing and delivery, detached-frame
   retirement, <iframe> discovery and fetch, frame presentation, completion
   and progress, and the frame capability trace. */

/* A child document needs a realm when anything in it can run script (the top-level scan above), when it holds a nested
   browsing context or plug-in the child realm would discover (object,
   embed, template content is not walked either), or when it has something
   a press reaches: presses into a frame dispatch through its realm. One the
   page made is spared the realm otherwise, and with frame_lite lazy_realm
   any is. */
static bool navigation_frame_document_needs_realm(const PocDocument *document)
{
    if (document == NULL || document->html == NULL
        || navigation_document_has_author_runtime_content(document))
        return true;
    static const char *const interactive[] = {
        "a", "area", "button", "input", "select", "textarea", "form",
        "label", "summary", "details", "object", "embed", "template",
        "portal", "fencedframe", "video", "audio", "dialog", "applet",
    };
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    size_t visited = 0;
    for (lxb_dom_node_t *node = root; node != NULL;) {
        if (++visited > NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT) return true;
        size_t length = 0;
        const char *name = document_element_name(node, &length);
        if (name != NULL) {
            for (size_t i = 0;
                 i < sizeof(interactive) / sizeof(interactive[0]); i++) {
                if (strlen(interactive[i]) == length
                    && strncasecmp(name, interactive[i], length) == 0)
                    return true;
            }
            size_t ignored = 0;
            if (document_attribute(node, "tabindex", &ignored) != NULL
                || document_attribute(node, "contenteditable", &ignored)
                       != NULL
                || document_attribute(node, "popover", &ignored) != NULL)
                return true;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        if (node == root) break;
        if (node != NULL) node = node->next;
    }
    return false;
}

/* Whether the frame has a document a snapshot can be drawn from: its realm,
   a document whose realm was stopped at its memory limit, or (lazy_realm) a
   document committed without one. */
static bool navigation_frame_presentable(const NavigationFrame *frame)
{
#if defined(TILEFINCH_FRAME_LITE)
    if (frame->lite_realm_skipped) return true;
#endif
    if (frame->local && frame->loaded) return true;
    return frame->runtime != NULL || frame->realm_memory_stopped;
}

static bool navigation_frame_element_hidden(
    NavigationSession *session, const NavigationFrame *frame);

enum {
    NAVIGATION_MESSAGE_TARGET_TOP = -1,
    NAVIGATION_MESSAGE_SOURCE_UNAVAILABLE = -2
};

static bool navigation_queue_frame_message(void *opaque,
                                           ScriptRuntime *source,
                                           long target_frame_handle,
                                           const char *json,
                                           const char *target_origin,
                                           const char *task_kind,
                                           uint64_t task_sequence,
                                           const uint8_t *key_bytes,
                                           size_t key_length)
{
    NavigationSession *session = opaque;
    if (session == NULL || source == NULL || json == NULL
        || target_origin == NULL) {
        return false;
    }
#if !defined(TILEFINCH_NO_TRACE)
    if (session->page.message_count == NAVIGATION_MESSAGE_LIMIT
        && (getenv("TILEFINCH_TRACE_FRAME_MESSAGES") != NULL
            || getenv("TILEFINCH_TRACE_FRAME_MESSAGE_DROPS") != NULL)) {
        fprintf(stderr,
                "frame-message-rejected reason=queue-full direction=%s "
                "source=%ld target=%ld\n",
                source == session->page.runtime ? "parent-to-child"
                                                : "child-to-parent",
                source == session->page.runtime ? 0L : -1L,
                target_frame_handle);
    }
#endif
    if (session->page.message_count == NAVIGATION_MESSAGE_LIMIT) return false;
    NavigationMessage *message =
        &session->page.messages[session->page.message_count];
    size_t json_length = strlen(json), origin_length = strlen(target_origin);
    if (json_length > SCRIPT_FRAME_MESSAGE_BYTE_LIMIT
        || key_length > SCRIPT_FRAME_MESSAGE_BYTE_LIMIT - json_length
        || (key_length != 0 && key_bytes == NULL)
        || origin_length > NAVIGATION_URL_LIMIT) {
        return false;
    }
    if (strcmp(target_origin, "*") != 0
        && strcmp(target_origin, "/") != 0) {
        char canonical[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
        if (!tilefinch_url_origin(
                target_origin, canonical, sizeof(canonical))
            || strcmp(canonical, target_origin) != 0) return false;
    }
    message->json = budget_malloc(session->budget, json_length + 1 + key_length);
    message->target_origin = budget_malloc(session->budget,
                                            origin_length + 1);
    if (message->json == NULL || message->target_origin == NULL) {
        navigation_free_frame_message(session->budget, message);
        memset(message, 0, sizeof(*message));
        return false;
    }
    memcpy(message->json, json, json_length + 1);
    memcpy(message->target_origin, target_origin, origin_length + 1);
    if (key_length != 0) {
        message->key_offset = json_length + 1;
        memcpy(message->json + message->key_offset, key_bytes, key_length);
        message->key_length = key_length;
    }
    message->source = source;
    if (session->next_frame_message_sequence != UINT64_MAX) {
        session->next_frame_message_sequence++;
    }
    message->sequence = session->next_frame_message_sequence;
    message->source_frame_handle = 0;
    const ScriptResult *source_result = &session->page.script_result;
    if (source != session->page.runtime) {
        for (size_t i = 0; i < session->page.frame_count; i++) {
            if (!session->page.frames[i]->retired
                && session->page.frames[i]->runtime == source) {
                source_result = &session->page.frames[i]->script_result;
                message->source_frame_handle =
                    session->page.frames[i]->parent_handle;
                message->source_generation =
                    session->page.frames[i]->lifecycle_generation;
                if (key_length != 0 && target_frame_handle <= 0) {
                    const NavigationFrame *parent = navigation_frame_parent(
                        session, session->page.frames[i]);
                    message->target_generation =
                        target_frame_handle == NAVIGATION_MESSAGE_TARGET_TOP
                        || parent == NULL ? session->page.instance_id
                                          : parent->lifecycle_generation;
                }
                if (session->page.frames[i]->opaque_origin) {
                    snprintf(message->source_origin,
                             sizeof(message->source_origin), "null");
                } else if (!tilefinch_url_origin(
                        session->page.frames[i]->url,
                        message->source_origin,
                        sizeof(message->source_origin))) {
                    message->source_frame_handle = 0;
                }
                break;
            }
        }
        if (message->source_frame_handle == 0) {
            navigation_free_frame_message(session->budget, message);
            memset(message, 0, sizeof(*message));
            return false;
        }
    } else if (!tilefinch_url_origin(
                   session->page.document_url, message->source_origin,
                   sizeof(message->source_origin))) {
        navigation_free_frame_message(session->budget, message);
        memset(message, 0, sizeof(*message));
        return false;
    } else {
        message->source_generation = session->page.instance_id;
    }
    message->target_frame_handle = target_frame_handle;
    if (target_frame_handle > 0) {
        bool target_found = false;
        for (size_t i = 0; i < session->page.frame_count; i++) {
            NavigationFrame *target = session->page.frames[i];
            if (!target->retired
                && target->parent_runtime == source
                && target->parent_handle == target_frame_handle) {
                message->target_generation = target->lifecycle_generation;
                target_found = true;
                break;
            }
        }
        if (!target_found) {
            navigation_free_frame_message(session->budget, message);
            memset(message, 0, sizeof(*message));
            /* WindowProxy creation can precede native iframe discovery by a
               turn.  Posting to that not-yet-known browsing context is a
               silent drop, not an internal engine failure exposed to page
               script. */
            session->frame_messages_dropped++;
            return true;
        }
    }
    session->page.message_count++;
    session->frame_messages_posted++;
    if (source == session->page.runtime) session->frame_messages_to_child++;
    else session->frame_messages_to_parent++;
#if !defined(TILEFINCH_NO_TRACE)
    const char *frame_trace_value = getenv("TILEFINCH_TRACE_FRAME_MESSAGES");
    if (frame_trace_value != NULL) {
        /* Explicitly opt-in because challenge payloads can contain transient
           tokens. Keep each record bounded even though the queue itself
           accepts larger structured-clone JSON. */
        size_t trace_limit = 2048;
        char *trace_end = NULL;
        unsigned long requested = strtoul(frame_trace_value, &trace_end, 10);
        if (trace_end != frame_trace_value && *trace_end == '\0'
            && requested >= 256 && requested <= 65536) {
            trace_limit = (size_t) requested;
        }
        fprintf(stderr,
                "frame-message-json sequence=%llu time-ms=%llu direction=%s "
                "source=%ld source-generation=%llu target=%ld "
                "target-generation=%llu json=\"%.*s\"\n",
                (unsigned long long) message->sequence,
                (unsigned long long) (navigation_now_us() / 1000u),
                source == session->page.runtime ? "parent-to-child"
                                                : "child-to-parent",
                message->source_frame_handle,
                (unsigned long long) message->source_generation,
                message->target_frame_handle,
                (unsigned long long) message->target_generation,
                (int) (json_length < trace_limit ? json_length : trace_limit),
                json);
    }
#endif
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    /* The last-message, event-log and reject-reason fields below are read
       only by the host interactive lab and tests. */
    const char *event = strstr(json, "\"event\":");
    if (event != NULL) {
        event = strchr(event + 8, '"');
        if (event != NULL) {
            event++;
            const char *end = strchr(event, '"');
            if (end != NULL) {
                size_t length = (size_t) (end - event);
                if (length >= sizeof(session->last_frame_message_event)) {
                    length = sizeof(session->last_frame_message_event) - 1;
                }
                memcpy(session->last_frame_message_event, event, length);
                session->last_frame_message_event[length] = '\0';
                session->last_frame_message_event_sequence =
                    message->sequence;
                session->last_frame_message_event_source =
                    message->source_frame_handle;
                session->last_frame_message_event_source_generation =
                    message->source_generation;
                char record[112];
                int written = snprintf(
                    record, sizeof(record), "%s:%.*s",
                    source == session->page.runtime ? "P>C" : "C>P",
                    (int) length, event);
                if (written > 0 && (size_t) written < sizeof(record)) {
                    size_t record_length = (size_t) written;
                    size_t used = strlen(session->frame_message_event_log);
                    while (used != 0
                           && used + 1 + record_length
                                  >= sizeof(session->frame_message_event_log)) {
                        char *separator = strchr(
                            session->frame_message_event_log, ',');
                        if (separator == NULL) {
                            session->frame_message_event_log[0] = '\0';
                            used = 0;
                            break;
                        }
                        size_t removed = (size_t) (
                            separator + 1 - session->frame_message_event_log);
                        memmove(session->frame_message_event_log,
                                separator + 1, used - removed + 1);
                        used -= removed;
                    }
                    snprintf(session->frame_message_event_log + used,
                             sizeof(session->frame_message_event_log) - used,
                             "%s%s", used == 0 ? "" : ",", record);
                }
                session->last_frame_message_enqueued_us = navigation_now_us();
                session->last_frame_message_source_generation =
                    message->source_generation;
                session->last_frame_message_target_generation =
                    message->target_generation;
                session->last_frame_message_task_sequence = task_sequence;
                snprintf(session->last_frame_message_task_kind,
                         sizeof(session->last_frame_message_task_kind), "%.*s",
                         96, task_kind == NULL ? "unknown" : task_kind);
                session->last_frame_message_pending_tasks =
                    source_result->pending_tasks;
                session->last_frame_message_root_timers =
                    source_result->root_timers;
                session->last_frame_message_root_network =
                    source_result->root_pending_network;
                session->last_frame_message_root_workers =
                    source_result->root_workers;
                session->last_frame_message_async_completed =
                    source_result->async_network_logical_completed;
                session->last_frame_message_async_rejected =
                    source_result->async_network_logical_rejected;
                session->last_frame_message_async_cancelled =
                    source_result->async_network_logical_cancelled;
                session->last_frame_message_async_timed_out =
                    source_result->async_network_logical_timed_out;
                session->last_frame_message_xhr_responses =
                    source_result->xhr_response_count;
                session->last_frame_message_promise_rejections =
                    source_result->promise_rejections;
                session->last_frame_message_callback_errors =
                    source_result->uncaught_callback_errors;
                session->last_frame_message_watchdog_polls =
                    source_result->watchdog_polls;
                session->last_frame_message_interrupted =
                    source_result->interrupted;
                if (length == 6 && memcmp(event, "reject", 6) == 0) {
                    const char *reason = strstr(json, "\"reason\":");
                    if (reason != NULL) {
                        reason += 9;
                        while (*reason == ' ' || *reason == '"') reason++;
                        const char *end = reason;
                        while (*end != '\0' && *end != '"' && *end != ','
                               && *end != '}') end++;
                        size_t reason_length = (size_t) (end - reason);
                        if (reason_length >=
                            sizeof(session->last_frame_reject_reason)) {
                            reason_length =
                                sizeof(session->last_frame_reject_reason) - 1;
                        }
                        memcpy(session->last_frame_reject_reason, reason,
                               reason_length);
                        session->last_frame_reject_reason[reason_length] = '\0';
                    }
                }
            }
        }
    }
#else
    (void) source_result;
    (void) task_kind;
    (void) task_sequence;
#endif
    return true;
}

bool navigation_test_configure_frame_messaging(
    NavigationSession *session, NavigationFrame *frame)
{
    if (session == NULL || frame == NULL || frame->runtime == NULL) {
        return false;
    }
    return script_runtime_configure_messaging(
        frame->runtime, true, true, false, true,
        navigation_queue_frame_message, session);
}

static NavigationFrame *frame_for_handle(NavigationSession *session,
                                         ScriptRuntime *parent_runtime,
                                         long handle)
{
    for (size_t i = 0; i < session->page.frame_count; i++) {
        if (!session->page.frames[i]->retired
            && session->page.frames[i]->parent_runtime == parent_runtime
            && session->page.frames[i]->parent_handle == handle) {
            return session->page.frames[i];
        }
    }
    return NULL;
}

static NavigationFrame *frame_for_runtime(NavigationSession *session,
                                          ScriptRuntime *runtime)
{
    if (session == NULL || runtime == NULL) return NULL;
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (!frame->retired && frame->runtime == runtime) return frame;
    }
    return NULL;
}

typedef enum {
    FRAME_KEEP_PROXY,
    FRAME_CLOSE_PROXY
} FrameProxyAction;

static bool navigation_retire_frame_tree(NavigationSession *session,
                                         NavigationFrame *frame,
                                         const char *reason,
                                         FrameProxyAction proxy);

static bool navigation_frame_presentation_dimensions(
    const NavigationSession *session, const NavigationFrame *frame,
    int *width, int *height);

bool navigation_deliver_frame_messages(NavigationSession *session)
{
    size_t delivered = 0;
    size_t deferred_run = 0;
    while (session->page.message_count != 0
           && delivered < NAVIGATION_MESSAGE_LIMIT) {
        NavigationMessage message = session->page.messages[0];
        memmove(session->page.messages, session->page.messages + 1,
                (session->page.message_count - 1)
                    * sizeof(*session->page.messages));
        session->page.message_count--;
        memset(&session->page.messages[session->page.message_count], 0,
               sizeof(*session->page.messages));
        ScriptRuntime *target = NULL;
        NavigationFrame *target_frame = NULL;
        NavigationFrame *target_owner_frame = NULL;
        NavigationFrame *source_frame = frame_for_runtime(
            session, message.source);
        long source_handle = message.source_frame_handle;
        bool lifecycle_valid = true;
        if (message.target_frame_handle > 0) {
            target_frame = frame_for_handle(
                session, message.source, message.target_frame_handle);
            if (target_frame != NULL
                && target_frame->lifecycle_generation
                       == message.target_generation) {
                target = target_frame->runtime;
                target_owner_frame = target_frame;
            } else {
                lifecycle_valid = false;
            }
        } else if (source_frame != NULL) {
            if (message.target_frame_handle
                == NAVIGATION_MESSAGE_TARGET_TOP) {
                target = session->page.runtime;
                target_owner_frame = NULL;
            } else {
                target = source_frame->parent_runtime;
                target_owner_frame = navigation_frame_parent(
                    session, source_frame);
            }
            lifecycle_valid = source_frame->parent_handle
                                  == message.source_frame_handle
                && source_frame->lifecycle_generation
                       == message.source_generation;
        } else {
            lifecycle_valid = false;
        }
        if (lifecycle_valid && message.key_length != 0) {
            /* Both ends of a private delivery must still name the queued
               documents, not a recycled browsing context or runtime. */
            lifecycle_valid = message.source == session->page.runtime
                ? message.source_generation == session->page.instance_id
                : source_frame != NULL
                    && source_frame->parent_handle == source_handle
                    && source_frame->lifecycle_generation
                           == message.source_generation;
            if (message.target_frame_handle <= 0) {
                uint64_t current_generation = target_owner_frame == NULL
                    ? session->page.instance_id
                    : target_owner_frame->lifecycle_generation;
                lifecycle_valid = lifecycle_valid
                    && message.target_generation == current_generation;
            }
        }
        /* A WindowProxy exists before its remote document has finished
           creating a ScriptRuntime.  postMessage queues a task against that
           stable browsing-context identity; it must not be mistaken for a
           message to a vanished target merely because frame loading has not
           reached runtime creation yet. Preserve FIFO order for that target
           by rotating the message to the tail. This also lets a ready sibling
           or parent task behind it run; returning it to the head used to make
           one slow iframe block every other browsing context. Stop after one
           complete deferred-only rotation so the bounded owner turn cannot
           spin. A loaded frame with no runtime is a genuine non-script target
           and continues through the ordinary drop path. */
        bool target_task_deferred = lifecycle_valid
            && ((target_frame != NULL && target == NULL
                 && !target_frame->retired && !target_frame->loaded
                 && target_frame->fetch_pending)
                || (target != NULL
                    && !script_runtime_message_dispatch_ready(target)));
        if (target_task_deferred) {
            session->page.messages[session->page.message_count] = message;
            session->page.message_count++;
            session->frame_messages_deferred++;
            deferred_run++;
            if (deferred_run > session->frame_message_max_deferred_run) {
                session->frame_message_max_deferred_run = deferred_run;
            }
            if (deferred_run >= session->page.message_count) break;
            continue;
        }
        deferred_run = 0;
        bool target_allowed = lifecycle_valid && target != NULL;
        const char *drop_reason = !lifecycle_valid
            ? "lifecycle" : target == NULL ? "target-missing" : NULL;
        if (target_allowed && strcmp(message.target_origin, "*") != 0) {
            if (strcmp(message.target_origin, "/") == 0) {
                /* Opaque-origin targetOrigin "/" matches only the sender's
                   own opaque origin, never another browsing context. */
                target_allowed = target == message.source;
            } else {
                char receiver_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
                if (target_owner_frame != NULL
                    && target_owner_frame->opaque_origin) {
                    snprintf(receiver_origin, sizeof(receiver_origin), "null");
                } else {
                    const char *receiver_url = target == session->page.runtime
                        ? session->page.document_url : target_owner_frame->url;
                    (void) url_origin(receiver_url, receiver_origin,
                                      sizeof(receiver_origin));
                }
                target_allowed = strcmp(message.target_origin,
                                        receiver_origin) == 0;
            }
            if (!target_allowed) drop_reason = "origin";
        }
        session->last_frame_message_sequence = message.sequence;
        session->last_frame_message_source = source_handle;
        session->last_frame_message_target =
            target == session->page.runtime ? 0
                : (target_frame != NULL ? message.target_frame_handle
                                        : (source_frame != NULL
                                               ? source_frame->parent_handle
                                               : 0));
        bool nested_top_message = message.target_frame_handle
                == NAVIGATION_MESSAGE_TARGET_TOP
            && source_frame != NULL
            && source_frame->parent_runtime != session->page.runtime;
        /* The top realm does not own a DOM handle for a nested iframe. Until
           the bounded WindowProxy table represents transitive descendants,
           expose a standards-safe null source rather than aliasing the
           nested parent's unrelated handle in the top document. */
        long dispatch_source_handle = target_frame == NULL
            ? (nested_top_message ? NAVIGATION_MESSAGE_SOURCE_UNAVAILABLE
                                  : source_handle)
            : 0;
#if defined(TILEFINCH_NO_TRACE)
        (void) drop_reason;
#endif
#if !defined(TILEFINCH_NO_TRACE)
        if (!target_allowed
            && (getenv("TILEFINCH_TRACE_FRAME_MESSAGES") != NULL
                || getenv("TILEFINCH_TRACE_FRAME_MESSAGE_DROPS") != NULL)) {
            fprintf(stderr,
                    "frame-message-dropped sequence=%llu reason=%s "
                    "source=%ld target=%ld\n",
                    (unsigned long long) message.sequence,
                    drop_reason == NULL ? "policy" : drop_reason,
                    source_handle, message.target_frame_handle);
        }
#endif
        bool ok = !target_allowed || script_runtime_dispatch_message_with_keys(
            target, message.json, message.source_origin,
            dispatch_source_handle, message.key_length == 0 ? NULL
                : (const uint8_t *) message.json + message.key_offset,
            message.key_length,
            target == session->page.runtime
                ? &session->page.script_result
                : &target_owner_frame->script_result);
        navigation_free_frame_message(session->budget, &message);
        if (!ok && navigation_retire_failed_document_refresh(
                session, target)) return false;
        if (!ok && target_owner_frame != NULL) {
            /* A failed child browsing context is contained like a crashed
               renderer process. It must not turn a later postMessage into a
               top-level navigation failure or leave queued pointers to the
               realm which is about to be destroyed. */
            ScriptRuntime *parent = target_owner_frame->parent_runtime;
            if (tilefinch_trace_js_roots()
                && target_owner_frame->runtime != NULL) {
                script_runtime_report_roots(
                    target_owner_frame->runtime, stderr, "frame-failed",
                    "child", target_owner_frame->parent_handle);
            }
            if (!navigation_retire_frame_tree(
                    session, target_owner_frame, "iframe failed",
                    FRAME_CLOSE_PROXY)
                && navigation_retire_failed_document_refresh(session, parent))
                return false;
            session->frames_failed++;
            session->frame_messages_dropped++;
            delivered++;
            continue;
        }
        if (!ok) {
            (void) navigation_retire_failed_document_refresh(
                session, target);
            return false;
        }
        if (target_allowed) session->frame_messages_delivered++;
        else session->frame_messages_dropped++;
        if (ok && target_allowed && target_owner_frame != NULL
            && script_runtime_consume_relayout(target)) {
            target_owner_frame->presentation_dirty = true;
        }
        delivered++;
    }
    /* The parent can resize an iframe without the child changing (Turnstile
       shrinks its widget frame from the default 300x150 to 300x65 after the
       child has painted). A snapshot taken at the old size was then drawn
       squashed into the new box; re-snapshot at the new size. A hidden
       frame's snapshot holds no pixels: draw it once the element is shown. */
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (frame->retired || !frame->loaded
            || !navigation_frame_presentable(frame)
            || frame->presentation == NULL || frame->presentation_dirty)
            continue;
        if (frame->presentation->hidden) {
            if (!navigation_frame_element_hidden(session, frame))
                frame->presentation_dirty = true;
            continue;
        }
        int width = 0, height = 0;
        if (navigation_frame_presentation_dimensions(
                session, frame, &width, &height)
            && (width != frame->presentation->width
                || height != frame->presentation->height))
            frame->presentation_dirty = true;
    }
    /* A mutating child message may rebuild at most one opaque child snapshot
       per owner tick. Remaining dirty children retain their flag, preventing
       an animation-heavy frame from forcing an unbounded raster cascade. */
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (frame->retired || !frame->loaded
            || !navigation_frame_presentable(frame)
            || !frame->presentation_dirty) continue;
        if (!navigation_refresh_frame_presentation_or_defer(
                session, frame)) return false;
        /* A permanently unpublishable frame (for example, one whose element
           was detached) keeps its retry latch, but must not starve a later
           child whose snapshot can be refreshed. The fixed frame table keeps
           this scan bounded; still stop after the first successful publish. */
        if (!frame->presentation_dirty) break;
    }
    return true;
}

static bool navigation_frame_element_connected(
    const NavigationSession *session, const NavigationFrame *frame)
{
    if (session == NULL || frame == NULL || frame->parent_runtime == NULL
        || frame->parent_handle <= 0) return false;
    lxb_dom_node_t *node = script_runtime_node_handle_resolve(
        frame->parent_runtime, frame->parent_handle);
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return true;
    }
    return false;
}

static void navigation_drop_frame_messages(NavigationSession *session,
                                           const NavigationFrame *frame)
{
    size_t write = 0;
    for (size_t read = 0; read < session->page.message_count; read++) {
        NavigationMessage *message = &session->page.messages[read];
        bool drop = (message->source == frame->runtime
                     && message->source_generation
                            == frame->lifecycle_generation)
            || (message->target_frame_handle == frame->parent_handle
                && message->target_generation
                       == frame->lifecycle_generation);
        if (drop) {
            navigation_free_frame_message(session->budget, message);
            session->frame_messages_dropped++;
            continue;
        }
        if (write != read) session->page.messages[write] = *message;
        write++;
    }
    for (size_t i = write; i < session->page.message_count; i++) {
        memset(&session->page.messages[i], 0,
               sizeof(session->page.messages[i]));
    }
    session->page.message_count = write;
}

static bool navigation_retire_detached_frames(NavigationSession *session)
{
    /* Slots can be reused. Retire the whole subtree before destroying a
       parent so a later slot never resolves through a dead runtime. */
    for (size_t cursor = session->page.frame_count; cursor != 0; cursor--) {
        size_t i = cursor - 1u;
        NavigationFrame *frame = session->page.frames[i];
        if (frame->retired
            || navigation_frame_element_connected(session, frame)) continue;
        ScriptRuntime *parent = frame->parent_runtime;
        if (tilefinch_trace_js_roots()
            && frame->runtime != NULL) {
            script_runtime_report_roots(frame->runtime, stderr,
                                        "pre-detach", "child",
                                        frame->parent_handle);
        }
        if (!navigation_retire_frame_tree(
                session, frame, "iframe detached", FRAME_CLOSE_PROXY)) {
            (void) navigation_retire_failed_document_refresh(session, parent);
            return false;
        }
        session->frames_detached++;
    }
    return true;
}

/* The document's frame elements in tree order. The caller frees *frames. */
static bool collect_iframes(Budget *budget, ScriptRuntime *runtime,
                            lxb_dom_node_t *node, long **frames,
                            size_t *count)
{
    if (runtime == NULL || node == NULL) return true;
    lxb_dom_node_t *boundary_parent = node->parent;
    size_t visited = 0, capacity = 0;
    while (node != NULL && node != boundary_parent
           && *count < NAVIGATION_FRAME_DISCOVERY_LIMIT) {
        if (++visited > NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT) return false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->ns == LXB_NS_HTML
            && node->local_name == LXB_TAG_IFRAME) {
            long handle = script_runtime_node_weak_handle(runtime, node);
            if (handle == 0) return false;
            if (*count == capacity) {
                capacity = capacity == 0 ? 8u : capacity * 2u;
                long *grown = budget_realloc(budget, *frames,
                                             capacity * sizeof(*grown));
                if (grown == NULL) return false;
                *frames = grown;
            }
            (*frames)[(*count)++] = handle;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != boundary_parent
               && node->next == NULL) node = node->parent;
        if (node == NULL || node == boundary_parent) break;
        node = node->next;
    }
    return true;
}

/* The element's entry, or with `grow` a free one for it. */
static NavigationFrameSource *navigation_frame_source(
    NavigationSession *session, ScriptRuntime *owner, long handle, bool grow)
{
    NavigationPage *page = &session->page;
    NavigationFrameSource *empty = NULL;
    for (size_t i = 0; i < page->frame_source_capacity; i++) {
        NavigationFrameSource *entry = &page->frame_sources[i];
        if (entry->owner == owner && entry->handle == handle) return entry;
        if (!entry->owner && !empty) empty = entry;
    }
    if (empty != NULL || !grow) return empty;
    size_t capacity = page->frame_source_capacity + 8u;
    NavigationFrameSource *grown = budget_realloc(
        session->budget, page->frame_sources, capacity * sizeof(*grown));
    if (grown == NULL) return NULL;
    memset(grown + page->frame_source_capacity, 0, 8u * sizeof(*grown));
    empty = grown + page->frame_source_capacity;
    page->frame_sources = grown;
    page->frame_source_capacity = capacity;
    return empty;
}

/* Whether another frame may start: the table has a place, and past the
   first few the page's memory holds the documents and realms of those on
   their way and of one more. *spare is a retired frame whose place it can
   take. */
static bool navigation_frame_room(const NavigationSession *session,
                                  NavigationFrame **spare)
{
    const NavigationPage *page = &session->page;
    size_t live = 0, coming = 0;
    *spare = NULL;
    for (size_t slot = 0; slot < page->frame_count; slot++) {
        if (page->frames[slot]->fetch_pending) coming++;
        if (!page->frames[slot]->retired) live++;
        else if (*spare == NULL) *spare = page->frames[slot];
    }
    return live < NAVIGATION_FRAME_LIMIT
        && (live < NAVIGATION_FRAME_UNASKED
            || (coming < NAVIGATION_FRAMES_COMING_LIMIT
                && budget_remaining(session->budget)
                       >= NAVIGATION_FRAME_ADMISSION_BYTES * (coming + 1u)));
}

/* A free place in the page's frame table. NULL when there is none; the
   element then waits for one. */
static NavigationFrame *navigation_frame_place(NavigationSession *session)
{
    NavigationPage *page = &session->page;
    NavigationFrame *frame;
    if (!navigation_frame_room(session, &frame)) return NULL;
    if (frame != NULL) {
        /* Retirement released everything it owned. */
        size_t slot = frame->slot;
        memset(frame, 0, sizeof(*frame));
        frame->slot = slot;
        return frame;
    }
    frame = budget_calloc(session->budget, 1u, sizeof(*frame));
    if (frame == NULL) return NULL;
    frame->slot = page->frame_count;
    page->frames[page->frame_count++] = frame;
    return frame;
}

static void navigation_frame_source_changed(void *opaque, ScriptRuntime *owner,
                                            long handle)
{
    NavigationSession *session = opaque;
    NavigationFrameSource *entry = navigation_frame_source(
        session, owner, handle, false);
    if (entry && entry->owner) {
        budget_free(session->budget, entry->request);
        entry->request = NULL;
        entry->state = FRAME_SOURCE_CHANGED;
    }
}

static void navigation_frame_source_reset(NavigationSession *session,
                                          NavigationFrameSource *entry)
{
    budget_free(session->budget, entry->request);
    *entry = (NavigationFrameSource){0};
}

/* Do not keep a dead realm's handle numbers across runtime address reuse.
   While the owner lives, forget only elements no longer in its document. */
static void navigation_prune_frame_sources(NavigationSession *session,
                                           ScriptRuntime *owner, bool retiring)
{
    NavigationPage *page = &session->page;
    if (!owner) return;
    for (size_t i = 0; i < page->frame_source_capacity; i++) {
        NavigationFrameSource *entry = &page->frame_sources[i];
        if (entry->owner != owner
            || (!retiring && script_runtime_node_handle_resolve_connected(
                                 owner, entry->handle))) continue;
        long handle = !retiring && entry->pinned ? entry->handle : 0;
        navigation_frame_source_reset(session, entry);
        /* A frame about to be retired still uses its element: the handle
           stays, and the element loads anew where it comes back. */
        if (handle != 0 && frame_for_handle(session, owner, handle) != NULL)
            *entry = (NavigationFrameSource){
                .owner = owner, .handle = handle, .pinned = true,
                .state = FRAME_SOURCE_CHANGED
            };
        else
            script_runtime_node_handle_release(owner, handle);
    }
}

static bool navigation_frame_posts(const NavigationFrame *frame)
{
    return frame != NULL && frame->request != NULL
        && frame->request->kind == SCRIPT_FRAME_POST;
}

/* The address of the document that asked for the frame's. */
static const char *navigation_frame_initiator(const NavigationFrame *frame)
{
    return frame->request != NULL && frame->request->initiator != NULL
        ? frame->request->initiator : frame->parent_url;
}

static TilefinchRequestContext navigation_frame_request_context(
    const NavigationSession *session, const NavigationFrame *frame)
{
    return (TilefinchRequestContext) {
        .target_url = frame == NULL ? NULL : frame->url,
        .initiator_url = frame == NULL ? NULL
            : frame->request != NULL && frame->request->own_opaque
                ? "https://opaque.invalid/"
                : navigation_frame_initiator(frame),
        .top_level_url = session == NULL ? NULL
                                         : session->page.document_url,
        .method = navigation_frame_posts(frame) ? "POST" : "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FRAME
    };
}

static uint64_t navigation_enqueue_frame_fetch(
    NavigationSession *session, NavigationFrame *frame,
    const char *client_hint_tokens, const char *client_hint_origin)
{
    if (session == NULL || frame == NULL
        || session->page.resource_scheduler == NULL) return 0;
    TilefinchRequestContext request_context =
        navigation_frame_request_context(session, frame);
    NavigationFrame *parent = navigation_frame_parent(session, frame);
    const TilefinchContentSecurityPolicy *parent_csp = parent == NULL
        ? &session->page.document.content_security_policy
        : &parent->document.content_security_policy;
    FetchRequest transport = {
        .allow_http_errors = true,
        .send_client_hints = client_hint_tokens != NULL,
        .client_hint_tokens = client_hint_tokens,
        .client_hint_origin = client_hint_origin,
        .send_low_client_hints = true,
        .accept = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
        .upgrade_insecure_requests = true,
        .body = navigation_frame_posts(frame) ? frame->request->body : NULL,
        .body_length = navigation_frame_posts(frame)
            ? frame->request->body_length : 0u,
        .content_type = navigation_frame_posts(frame)
            && frame->request->content_type[0] != '\0'
            ? frame->request->content_type : NULL,
        .user_agent = session->diagnostic_frame_safari
            ? "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 Mobile/15E148 Safari/604.1"
            : NULL
    };
    FetchPreparedPageRequest prepared;
    if (!fetch_prepare_page_request_context(
            &request_context, navigation_frame_initiator(frame),
            frame->referrer_policy, session->browser_session,
            parent_csp, NULL,
            &transport, &prepared, NULL)) return 0;
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    if (request == NULL) return 0;
    /* Inline app documents share the page's bounded per-script allowance.
       Responses remain charged to the shared Budget and capped at 8 MiB. */
    size_t frame_bytes = session->maximum_script_file_bytes;
    if (frame_bytes < 512u * 1024u) frame_bytes = 512u * 1024u;
    if (frame_bytes > 8u * 1024u * 1024u) frame_bytes = 8u * 1024u * 1024u;
    return fetch_scheduler_enqueue(
        session->page.resource_scheduler, frame->url, request,
        frame_bytes, 15000);
}

/* A child frame's scripts share the page's per-script source ceiling:
   memory-based admission decides whether each one compiles. A fixed
   512 KiB here refused DataDome's 523 KB challenge script inside its
   iframe on etsy.com and nytimes.com. */
static size_t navigation_frame_script_file_bytes(
    const NavigationSession *session)
{
    return session->maximum_script_file_bytes != 0
        ? session->maximum_script_file_bytes : 512u * 1024u;
}

static bool navigation_frame_descends_from(
    const NavigationSession *session, const NavigationFrame *candidate,
    size_t ancestor_slot)
{
    if (session == NULL || candidate == NULL) return false;
    size_t parent_plus_one = candidate->parent_frame_slot_plus_one;
    for (size_t depth = 0;
         parent_plus_one != 0 && depth < NAVIGATION_FRAME_LIMIT; depth++) {
        size_t slot = parent_plus_one - 1u;
        if (slot == ancestor_slot) return true;
        if (slot >= session->page.frame_count) return false;
        parent_plus_one =
            session->page.frames[slot]->parent_frame_slot_plus_one;
    }
    return false;
}

/* A replacement owns the element's existing WindowProxy. Only a detach
   or failure should close it, and a failed close must not leak the slot. */
static bool navigation_retire_frame_slot(NavigationSession *session,
                                         NavigationFrame *frame,
                                         const char *reason,
                                         FrameProxyAction proxy)
{
    navigation_prune_frame_sources(session, frame->runtime, true);
    navigation_frame_cancel_fetch(session, frame, reason);
    navigation_drop_frame_messages(session, frame);
    frame->retired = true;
    bool ok = proxy == FRAME_KEEP_PROXY || frame->parent_runtime == NULL
        || script_runtime_set_frame_window_state(
            frame->parent_runtime, frame->parent_handle, false, false, false,
            NULL, false, navigation_frame_parent_result(session, frame));
    navigation_frame_dispose(session, frame);
    return ok;
}

static void navigation_retire_frame_descendants(
    NavigationSession *session, size_t ancestor_slot,
    const char *reason)
{
    if (session == NULL) return;
    for (size_t cursor = session->page.frame_count; cursor != 0; cursor--) {
        size_t slot = cursor - 1u;
        NavigationFrame *candidate = session->page.frames[slot];
        if (candidate->retired || slot == ancestor_slot
            || !navigation_frame_descends_from(
                   session, candidate, ancestor_slot)) continue;
        /* The parent realm is going away too: never call into it. */
        (void) navigation_retire_frame_slot(
            session, candidate, reason, FRAME_KEEP_PROXY);
    }
}

/* A repaint can replace the pixels in place. Comparing the old and new
   DRAW_IMAGE pointers then cannot tell the renderer what changed. */
static void navigation_damage_frame_snapshot(NavigationSession *session,
                                             const ImageResource *image)
{
    if (image == NULL) return;
    const LayoutDocument *layout = &session->page.layout;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_IMAGE || command->image != image) continue;
        navigation_damage_add(&session->relayout_damage_left, &session->relayout_damage_top,
                   &session->relayout_damage_right, &session->relayout_damage_bottom,
                   command);
        session->relayout_damage_valid = true;
    }
}

/* The visible pixels belong to the surviving parent, not the child being
   destroyed. Remap all borrowed image commands before the next paint. */
static void navigation_remove_frame_snapshot(NavigationSession *session,
                                             NavigationFrame *frame)
{
    NavigationFrame *parent = navigation_frame_parent(session, frame);
    ImageResources *images = navigation_frame_parent_images(session, frame);
    size_t count = images->count;
    const ImageResource *snapshot = images_find_node(images, frame->element);
    if (!snapshot || !snapshot->adopted_surface) return;
    uint8_t remap[IMAGE_TRACKED_NODE_LIMIT];
    if (!images_remove_frame_snapshot(images, frame->element, remap)) return;
    images_retarget_plan_discard(images);
    if (parent) parent->presentation_dirty = true;
    if (parent && !parent->presentation) return;
    LayoutDocument *layout = parent ? &parent->presentation->layout
                                    : &session->page.layout;
    if (!parent) {
        navigation_damage_frame_snapshot(session, snapshot);
        session->canvas_paint_damage_pending = false;
        memset(session->painted_canvas_damage, 0,
               sizeof(session->painted_canvas_damage));
        navigation_publish_layout(session);
        if (session->image_table_moved)
            session->image_table_moved(session->image_table_moved_opaque,
                session, (uintptr_t) images->items, count, remap);
    }
    (void) layout_remap_image_resources(layout, remap, count, images);
    layout->image_resource_count = images->count;
    script_runtime_set_layout(frame->parent_runtime, layout,
        parent ? parent->presentation->height : session->viewport.css_height);
}

static bool navigation_retire_frame_tree(NavigationSession *session,
                                         NavigationFrame *frame,
                                         const char *reason,
                                         FrameProxyAction proxy)
{
    navigation_retire_frame_descendants(
        session, frame->slot, reason);
    navigation_remove_frame_snapshot(session, frame);
    return navigation_retire_frame_slot(session, frame, reason, proxy);
}

/* A child realm out of memory stops on its own, as a crashed renderer takes
   down only its frame. Each frame has its own QuickJS runtime, allocator
   pool and heap limit; what it shares with the page's realm is the page
   Budget, so the harm an exhausted child does the page is the memory it
   keeps holding (fpt.live.com's fingerprint frame on login.live.com held
   5 MB after toDataURL ran it out, and the page's next layout was refused
   and retired the page's realm). Stopping the child gives its heap back at
   once, at an owner-turn boundary, never inside a call the parent made.
   Its descendants, whose WindowProxies the child realm owned, go with it;
   its document stays and is drawn without scripts, as a top-level page
   whose realm was retired. The author already saw a catchable
   InternalError in the task that ran out.

   The realm is judged as the page's is (navigation_judge_realm_memory):
   after a refusal by its own limit or the page Budget, by the heap it can
   obtain once collected, however the refusal surfaced. */
NavigationScriptMemoryVerdict navigation_stop_exhausted_frame_realm(
    NavigationSession *session, NavigationFrame *frame)
{
    if (frame->retired || frame->runtime == NULL)
        return NAVIGATION_SCRIPT_MEMORY_UNREFUSED;
    NavigationScriptMemoryVerdict verdict = navigation_judge_realm_memory(
        frame->runtime, &frame->realm_refusals_seen,
        &frame->realm_memory_kept_low, "frame");
    if (verdict != NAVIGATION_SCRIPT_MEMORY_STOPPED) return verdict;
    size_t slot = frame->slot;
    navigation_retire_frame_descendants(
        session, slot, "ancestor iframe stopped at its memory limit");
    navigation_drop_frame_messages(session, frame);
    navigation_prune_frame_sources(session, frame->runtime, true);
    navigation_frame_stop_runtime(frame);
    frame->realm_memory_stopped = true;
    frame->script_result.success = false;
    snprintf(frame->script_result.summary,
             sizeof(frame->script_result.summary),
             "JavaScript stopped at its memory limit");
    session->frames_memory_stopped++;
    return verdict;
}

/* After work that can run child realms outside their own turn (message
   delivery), judge each that was refused. True when any was. */
bool navigation_stop_exhausted_frame_realms(NavigationSession *session)
{
    bool refused = false;
    for (size_t i = 0; i < session->page.frame_count; i++)
        refused |= navigation_stop_exhausted_frame_realm(
                       session, session->page.frames[i])
            != NAVIGATION_SCRIPT_MEMORY_UNREFUSED;
    return refused;
}

/* A page realm that has run out of heap is retired the same way wherever
   that is noticed: its DOM, stylesheet and layout stay, scripts stop with
   "JavaScript stopped at its memory limit", and the static-content cascade
   is rebuilt. A realm refused but kept, or never refused, is left running
   (the verdict says which), so the caller's failure keeps its own
   handling. */
static NavigationScriptMemoryVerdict navigation_retire_exhausted_page_realm(
    NavigationSession *session, const char *where)
{
    NavigationScriptMemoryVerdict verdict =
        navigation_assess_script_memory(session, where);
    if (verdict != NAVIGATION_SCRIPT_MEMORY_STOPPED) return verdict;
    /* A refused rebuild keeps the committed layout usable. */
    (void) navigation_relayout_static_fallback(session);
    return verdict;
}

/* The parent realm could not set up an iframe it discovered (on a page at
   its JS heap limit, creating the frame's WindowProxy runs out of memory).
   That costs the frame, not the document: drop the frame's record, fetch and
   queued messages, and stop discovery in this context for this pass. A top
   realm that is out of heap is retired as for any other script OOM, so the
   page commits and paints without JavaScript. Returns false only when a
   failed DOM refresh has already destroyed the page, which stays a refused
   commit. */
static bool navigation_contain_frame_setup_failure(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    size_t parent_frame_slot_plus_one, NavigationFrame *frame)
{
    if (session->page.runtime == NULL
        || navigation_retire_failed_document_refresh(
               session, parent_runtime)) return false;
    session->frames_failed++;
    if (frame != NULL && !frame->retired)
        (void) navigation_retire_frame_tree(
            session, frame, "iframe setup failed", FRAME_KEEP_PROXY);
    if (parent_frame_slot_plus_one == 0
        && navigation_retire_exhausted_page_realm(session, "frame-setup")
               == NAVIGATION_SCRIPT_MEMORY_STOPPED) return true;
    /* The realm survives (a child frame's realm, or a refusal that left
       room): its WindowProxy for the element must not claim a live browsing
       context that has no C frame behind it, so mark it closed. */
    if (frame != NULL) {
        (void) script_runtime_set_frame_window_state(
            parent_runtime, frame->parent_handle, false, false, false, NULL,
            false, navigation_frame_parent_result(session, frame));
        if (navigation_retire_failed_document_refresh(
                session, parent_runtime)) return false;
    }
    return true;
}

/* A frame's load or error event runs author handlers in the parent realm. A
   handler that runs the top realm out of heap retires it as for any other
   script OOM; *retired then tells the caller that parent_runtime is gone (it
   ends discovery). False keeps the event's own failures (a DOM refresh that
   destroyed the page, a refused relayout) transactional.

   The realms can also be gone without this function retiring them: the
   relayout a handler's mutation requests (or, before the event, the one
   that published the frame's snapshot) may be refused for memory and lay
   the page out again as static, retiring every realm. parent_runtime is
   then freed, so its liveness is decided from the page's own pointers
   before each use, and that retirement is reported the same way. */
static bool navigation_dispatch_frame_event_contained(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    size_t parent_frame_slot_plus_one, lxb_dom_node_t *node,
    const char *event_type, bool *retired)
{
    *retired = false;
    if (!navigation_frame_parent_realm_live(
            session, parent_runtime, parent_frame_slot_plus_one)) {
        /* Every realm already stopped with the page kept: nothing can
           listen. Anything else stays the refusal it always was. */
        *retired = session->page.loaded && session->page.runtime == NULL;
        return *retired;
    }
    if (!navigation_dispatch_frame_parent_event(
            session, parent_runtime, parent_frame_slot_plus_one, node,
            event_type)) return false;
    if (!navigation_frame_parent_realm_live(
            session, parent_runtime, parent_frame_slot_plus_one)) {
        *retired = true;
        return true;
    }
    *retired = parent_frame_slot_plus_one == 0
        && navigation_retire_exhausted_page_realm(session, "frame-event")
               == NAVIGATION_SCRIPT_MEMORY_STOPPED;
    return true;
}

/* A frame that could not load reports load all the same (it shows an error
   document): a frame never fires `error`, and a page that waits for this one
   would wait forever. */
static bool navigation_dispatch_frame_setup_error(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    size_t parent_frame_slot_plus_one, lxb_dom_node_t *node, bool *retired)
{
    return navigation_dispatch_frame_event_contained(
        session, parent_runtime, parent_frame_slot_plus_one, node, "load",
        retired);
}

/* How far the element is from the screen, for the order frames start in:
   none for one on it or in a document not laid out yet, the most for one
   with no box. */
static int navigation_frame_distance(const NavigationSession *session,
                                     const LayoutDocument *layout,
                                     const lxb_dom_node_t *node)
{
    if (layout == NULL || layout->node_box_count == 0) return 0;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL) return INT_MAX;
    const NavigationEntry *entry = navigation_current(session);
    int top = layout == &session->page.layout && entry != NULL
        ? entry->scroll_y : 0;
    int bottom = top + session->viewport.css_height;
    if (box->y + box->height < top) return top - (box->y + box->height);
    return box->y > bottom ? box->y - bottom : 0;
}

/* Memory decides how many frames run, so the ones a reader sees first
   start first; equally near ones keep their tree order. */
static void navigation_order_frames(NavigationSession *session,
                                    ScriptRuntime *runtime,
                                    const LayoutDocument *layout,
                                    long *handles, size_t count)
{
    if (count <= NAVIGATION_FRAME_UNASKED) return;
    int *distance = budget_malloc(session->budget, count * sizeof(*distance));
    if (distance == NULL) return;
    for (size_t i = 0; i < count; i++) {
        long handle = handles[i];
        int far = navigation_frame_distance(
            session, layout,
            script_runtime_node_handle_resolve_connected(runtime, handle));
        size_t at = i;
        for (; at != 0 && distance[at - 1u] > far; at--) {
            distance[at] = distance[at - 1u];
            handles[at] = handles[at - 1u];
        }
        distance[at] = far;
        handles[at] = handle;
    }
    budget_free(session->budget, distance);
}

static bool navigation_load_frame_list(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    const char *parent_url, size_t parent_frame_slot_plus_one,
    const long *handles, size_t count);

/* Have the document's owner look at its frame elements again. */
static void navigation_rescan_frames(NavigationSession *session,
                                     ScriptRuntime *owner)
{
    NavigationFrame *frame = frame_for_runtime(session, owner);
    if (frame != NULL) frame->discovery_generation = 0;
    else session->page.frame_discovery_generation = 0;
}

static bool navigation_load_frames_for_context(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    const PocDocument *parent_document, const char *parent_url,
    size_t parent_frame_slot_plus_one)
{
    if (session == NULL || parent_runtime == NULL
        || parent_document == NULL || parent_document->html == NULL
        || parent_url == NULL) return true;
    /* Skip the full-DOM walk when no <iframe> or <frame> has ever been
       inserted into this document. */
    if (document_frames_impossible(parent_document)) {
        if (session->page.frame_source_capacity != 0)
            navigation_prune_frame_sources(session, parent_runtime, false);
        return true;
    }
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->frame_tree_scans++;
#endif
    long *handles = NULL;
    size_t count = 0;
    if (!collect_iframes(
            session->budget, parent_runtime,
            lxb_dom_interface_node(parent_document->html), &handles,
            &count)) {
        budget_free(session->budget, handles);
        /* An oversized document loses frame discovery for this pass, but a
           bounded scan overflow must not abort an otherwise healthy runtime
           advance: the page keeps rendering, and a later mutation retries
           discovery. This holds for the top document as well as for a
           nested child. */
        session->frames_failed++;
        return true;
    }
    navigation_prune_frame_sources(session, parent_runtime, false);
    if (count == 0) return true;
    const LayoutDocument *layout = &session->page.layout;
    if (parent_frame_slot_plus_one != 0) {
        const NavigationFrame *parent =
            session->page.frames[parent_frame_slot_plus_one - 1u];
        layout = parent->presentation == NULL ? NULL
            : &parent->presentation->layout;
    }
    navigation_order_frames(session, parent_runtime, layout, handles, count);
    bool ok = navigation_load_frame_list(
        session, parent_runtime, parent_url, parent_frame_slot_plus_one,
        handles, count);
    budget_free(session->budget, handles);
    return ok;
}

static const TilefinchContentSecurityPolicy *navigation_frame_parent_csp(
    const NavigationSession *session, size_t parent_frame_slot_plus_one)
{
    return parent_frame_slot_plus_one == 0
        ? &session->page.document.content_security_policy
        : &session->page.frames[parent_frame_slot_plus_one - 1u]
               ->document.content_security_policy;
}

/* The document a data: URL holds, with an origin of its own. NULL when it
   holds none or the parent's policy refuses it. */
static ScriptFrameNavigation *navigation_frame_data_document(
    NavigationSession *session, const char *source, size_t length,
    size_t parent_frame_slot_plus_one)
{
    char *url = length > SCRIPT_FRAME_DOCUMENT_LIMIT ? NULL
        : budget_malloc(session->budget, length + 1u);
    if (url == NULL) return NULL;
    memcpy(url, source, length);
    url[length] = '\0';
    unsigned char *data = NULL;
    size_t data_length = 0;
    char media[64], type[128];
    ScriptFrameNavigation *request = NULL;
    if (tilefinch_csp_allows_request(
            navigation_frame_parent_csp(session, parent_frame_slot_plus_one),
            TILEFINCH_DESTINATION_FRAME, url)
        && data_url_decode(session->budget, url, length,
                           SCRIPT_FRAME_DOCUMENT_LIMIT, &data, &data_length,
                           media, sizeof(media)) == DATA_URL_DECODED) {
        data_url_content_type(url, length, type, sizeof(type));
        request = script_frame_navigation_create(
            session->budget, SCRIPT_FRAME_DOCUMENT, url, NULL, type,
            (const char *) data, data_length);
        if (request != NULL) request->opaque = true;
    }
    budget_free(session->budget, data);
    budget_free(session->budget, url);
    return request;
}

/* Whether the document that asks may send this, if it is a form. */
static bool navigation_frame_form_allowed(
    const ScriptFrameNavigation *request, const PocDocument *document,
    uint32_t sandbox_flags)
{
    return (request->kind != SCRIPT_FRAME_FORM
            && request->kind != SCRIPT_FRAME_POST)
        || (tilefinch_frame_sandbox_allows(sandbox_flags,
                                           TILEFINCH_SANDBOX_ALLOW_FORMS)
            && tilefinch_csp_allows_form_action(
                   &document->content_security_policy, request->url));
}

/* Where a frame's own document goes (its links, its forms, its Location):
   the element that holds it loads the address, asked for by that document. */
void navigation_follow_frame(NavigationSession *session,
                             NavigationFrame *frame)
{
    char url[NAVIGATION_URL_LIMIT];
    bool reload = false;
    ScriptFrameNavigation *asked = script_runtime_take_frame_navigation(
        frame->runtime, SCRIPT_FRAME_SELF);
    if (asked == NULL) {
        if (!script_runtime_consume_navigation(
                frame->runtime, url, sizeof(url), NULL, &reload, NULL)
            || (reload && frame->local)) return;
        asked = script_frame_navigation_create(
            session->budget, SCRIPT_FRAME_GET, url, frame->url, "", NULL, 0);
    }
    if (asked == NULL) return;
    asked->reload |= reload;
    if (frame->parent_runtime == NULL
        || (asked->kind != SCRIPT_FRAME_GET && asked->kind != SCRIPT_FRAME_FORM
            && asked->kind != SCRIPT_FRAME_POST)
        || !navigation_frame_form_allowed(asked, &frame->document,
                                          frame->sandbox_flags)) {
        budget_free(session->budget, asked);
        return;
    }
    asked->own = true;
    asked->own_opaque = frame->opaque_origin;
    char policy[sizeof(frame->referrer_policy)];
    memcpy(policy, frame->referrer_policy, sizeof(policy));
    (void) navigation_scan_document_referrer_policy(&frame->document, policy);
    asked->own_referrer_policy = tilefinch_referrer_policy_code(
        policy, strlen(policy), true);
    script_runtime_queue_frame_navigation(
        frame->parent_runtime, frame->parent_handle, asked);
}

static bool frame_source_starts(const char *source, size_t length,
                                const char *scheme)
{
    size_t size = strlen(scheme);
    return length >= size && strncasecmp(source, scheme, size) == 0;
}

/* Where the element's document comes from: *request when it is not a plain
   GET of `url`, *blank when it is the blank document. Takes a script's
   navigation in *request, or reads the attributes when there is none. False
   when the document is still to come from the script. */
static bool navigation_frame_resolve(
    NavigationSession *session, lxb_dom_node_t *node, const char *parent_url,
    size_t parent_frame_slot_plus_one, ScriptFrameNavigation **request,
    char url[NAVIGATION_URL_LIMIT], bool *blank)
{
    ScriptFrameNavigation *given = *request;
    *blank = false;
    /* The document in memory takes its parent's origin and base. */
    snprintf(url, NAVIGATION_URL_LIMIT, "%s", parent_url);
    if (given != NULL && given->kind == SCRIPT_FRAME_DOCUMENT) {
        if (given->opaque) {
            snprintf(url, NAVIGATION_URL_LIMIT, "%s://opaque.invalid/",
                     strncmp(parent_url, "https:", 6) == 0 ? "https" : "http");
        }
        /* A policy speaks of blob: addresses; the page's own markup has
           none it could speak of. */
        if (!frame_source_starts(given->url, strlen(given->url), "blob:")
            || tilefinch_csp_allows_request(
                   navigation_frame_parent_csp(session,
                                               parent_frame_slot_plus_one),
                   TILEFINCH_DESTINATION_FRAME, given->url)) return true;
        budget_free(session->budget, given);
        *request = NULL;
        *blank = true;
        return true;
    }
    if (given != NULL && given->kind == SCRIPT_FRAME_BLANK) {
        *blank = true;
        return true;
    }
    size_t srcdoc_length = 0, length = 0;
    const char *srcdoc = given != NULL ? NULL
        : document_attribute(node, "srcdoc", &srcdoc_length);
    if (srcdoc != NULL) {
        /* HTML: never in quirks mode, whatever its doctype (frames.js). */
        static const char doctype[] = "<!doctype html>";
        size_t prefix = sizeof(doctype) - 1u;
        char *text = srcdoc_length > SCRIPT_FRAME_DOCUMENT_LIMIT ? NULL
            : budget_malloc(session->budget, prefix + srcdoc_length + 1u);
        if (text != NULL) {
            memcpy(text, doctype, prefix);
            memcpy(text + prefix, srcdoc, srcdoc_length);
            *request = script_frame_navigation_create(
                session->budget, SCRIPT_FRAME_DOCUMENT, "about:srcdoc",
                NULL, "text/html", text, prefix + srcdoc_length);
            budget_free(session->budget, text);
        }
        *blank = *request == NULL;
        return true;
    }
    const char *source = given != NULL ? given->url
        : document_attribute(node, "src", &length);
    if (given != NULL) length = strlen(source);
    if (source == NULL) source = "";
    while (length != 0 && (unsigned char) *source <= ' ') source++, length--;
    if (frame_source_starts(source, length, "blob:")) {
        budget_free(session->budget, given);
        *request = NULL;
        return false;
    }
    if (frame_source_starts(source, length, "data:")) {
        *request = navigation_frame_data_document(
            session, source, length, parent_frame_slot_plus_one);
        budget_free(session->budget, given);
        *blank = *request == NULL;
        /* An origin nothing else has, so no request the document makes can
           pass for its parent's. */
        snprintf(url, NAVIGATION_URL_LIMIT, "%s://opaque.invalid/",
                 strncmp(parent_url, "https:", 6) == 0 ? "https" : "http");
        return true;
    }
    char reference[NAVIGATION_URL_LIMIT];
    if (given != NULL && length >= sizeof(reference)) {
        budget_free(session->budget, given);
        *request = NULL;
        return false;
    }
    *blank = length == 0 || length >= sizeof(reference);
    if (!*blank) {
        memcpy(reference, source, length);
        reference[length] = '\0';
        /* about:, javascript: and what else is no request leaves the
           frame's document blank. */
        *blank = !fetch_resolve_url(parent_url, reference, url,
                                    NAVIGATION_URL_LIMIT)
            || (strncmp(url, "http://", 7) != 0
                && strncmp(url, "https://", 8) != 0);
        if (*blank && !frame_source_starts(source, length, "about:")
            && !frame_source_starts(source, length, "javascript:"))
            session->frames_failed++;
    }
    return true;
}

/* A script sent the frame to another fragment of the document it shows:
   that document stays, and hears of it. */
static bool navigation_frame_follow_fragment(
    NavigationSession *session, NavigationFrame *frame,
    const ScriptFrameNavigation *request, const char *url)
{
    const char *fragment = strchr(url, '#');
    char current[NAVIGATION_URL_LIMIT];
    if (fragment == NULL || frame == NULL || frame->retired || frame->local
        || !frame->loaded || frame->fetch_pending || frame->runtime == NULL
        || request == NULL || request->kind != SCRIPT_FRAME_GET
        || request->reload
        || !script_runtime_copy_document_url(frame->runtime, current,
                                             sizeof(current))
        || strcspn(current, "#") != (size_t) (fragment - url)
        || memcmp(current, url, (size_t) (fragment - url)) != 0) return false;
    snprintf(frame->url, sizeof(frame->url), "%s", url);
    (void) script_runtime_commit_same_document(frame->runtime, url, current,
                                               NULL);
    char parent_origin[NAVIGATION_URL_LIMIT], origin[NAVIGATION_URL_LIMIT];
    bool same_origin = !frame->opaque_origin
        && url_origin(frame->parent_url, parent_origin, sizeof(parent_origin))
        && url_origin(url, origin, sizeof(origin))
        && strcmp(parent_origin, origin) == 0;
    (void) script_runtime_set_frame_window_state(
        frame->parent_runtime, frame->parent_handle, true, same_origin,
        frame->opaque_origin, frame->url, false,
        navigation_frame_parent_result(session, frame));
    return true;
}

static bool navigation_load_frame_list(
    NavigationSession *session, ScriptRuntime *parent_runtime,
    const char *parent_url, size_t parent_frame_slot_plus_one,
    const long *handles, size_t count)
{
    bool realm_retired = false;
    if (parent_frame_slot_plus_one == 0
        && !script_runtime_configure_messaging(
            parent_runtime, false, true, false, true,
            navigation_queue_frame_message, session)) {
        return navigation_contain_frame_setup_failure(
            session, parent_runtime, parent_frame_slot_plus_one, NULL);
    }
    script_runtime_watch_frame_sources(parent_runtime, navigation_frame_source_changed);
    const NavigationFrame *container = parent_frame_slot_plus_one == 0 ? NULL
        : session->page.frames[parent_frame_slot_plus_one - 1u];
    for (size_t i = 0; i < count; i++) {
        lxb_dom_node_t *node = script_runtime_node_handle_resolve_connected(
            parent_runtime, handles[i]);
        if (node == NULL) continue;
        long parent_handle = handles[i];
        NavigationFrame *frame = frame_for_handle(session, parent_runtime, parent_handle);
        NavigationFrameSource *entry = navigation_frame_source(
            session, parent_runtime, parent_handle, true);
        size_t sandbox_length = 0;
        const char *sandbox = document_attribute(
            node, "sandbox", &sandbox_length);
        uint32_t sandbox_flags = tilefinch_frame_sandbox_parse(
            sandbox, sandbox_length, sandbox != NULL);
        /* What a sandbox takes from a document stays taken in its frames. */
        if (container != NULL && container->sandbox_flags != 0u)
            sandbox_flags = sandbox_flags == 0u ? container->sandbox_flags
                : sandbox_flags & container->sandbox_flags;
        ScriptFrameNavigation *request = script_runtime_take_frame_navigation(
            parent_runtime, parent_handle);
        bool scripted = request != NULL;
        if (scripted && request->kind == SCRIPT_FRAME_ATTRIBUTES) {
            budget_free(session->budget, request);
            request = NULL;
            if (entry) entry->state = FRAME_SOURCE_CHANGED;
            scripted = false;
        } else if (!scripted && entry && entry->request != NULL
                   && entry->state == FRAME_SOURCE_CHANGED) {
            request = entry->request;
            entry->request = NULL;
            scripted = true;
        }
        if (scripted && !request->own
            && !navigation_frame_form_allowed(
                   request, parent_frame_slot_plus_one == 0
                       ? &session->page.document : &container->document,
                   container == NULL ? 0u : container->sandbox_flags)) {
            budget_free(session->budget, request);
            continue;
        }
        /* Redirects and retries change frame->url, never the element's
           request. A failed load has no live frame but was attempted too. */
        if (!entry || (!scripted && entry->owner
                       && entry->state != FRAME_SOURCE_CHANGED
                       /* A fetched document starts again under a new sandbox;
                          what the page wrote stays (docs/SECURITY_MODEL.md). */
                       && (!frame || frame->local || entry->scripted
                           || frame->sandbox_flags == sandbox_flags))) {
            budget_free(session->budget, request);
            continue;
        }
        char resolved_url[NAVIGATION_URL_LIMIT];
        bool blank;
        if (!navigation_frame_resolve(session, node, parent_url,
                                      parent_frame_slot_plus_one, &request,
                                      resolved_url, &blank)) {
            /* A blob: address is the script's to hand over; until it does
               there is nothing to load. */
            continue;
        }
        if (!blank && navigation_frame_follow_fragment(session, frame, request,
                                                       resolved_url)) {
            budget_free(session->budget, request);
            entry->state = FRAME_SOURCE_ATTEMPTED;
            continue;
        }
        bool reported = request != NULL && request->kind == SCRIPT_FRAME_BLANK;
        bool pinned = entry->pinned || !blank;
        navigation_frame_source_reset(session, entry);
        *entry = (NavigationFrameSource){
            .owner = parent_runtime, .handle = parent_handle,
            .scripted = scripted, .pinned = pinned
        };
        if (!blank) (void) script_runtime_node_handle(parent_runtime, node);
        if (frame != NULL && !frame->retired) {
            (void) navigation_retire_frame_tree(
                session, frame, "iframe source changed", FRAME_KEEP_PROXY);
        }
        if (blank) {
            budget_free(session->budget, request);
            /* A blank document needs no realm of its own until something is
               put into it. */
            if (!reported && !navigation_dispatch_frame_event_contained(
                    session, parent_runtime, parent_frame_slot_plus_one,
                    node, "load", &realm_retired)) return false;
            if (realm_retired) return true;
            continue;
        }
        session->frames_discovered++;
        frame = navigation_frame_place(session);
        if (frame == NULL) {
            entry = navigation_frame_source(session, parent_runtime,
                                            parent_handle, false);
            /* It loads, and says so, once there is room. */
            entry->state = FRAME_SOURCE_WAITING_FOR_SLOT;
            entry->request = request;
            continue;
        }
        snprintf(frame->url, sizeof(frame->url), "%s", resolved_url);
        frame->request = request;
        frame->local = request != NULL
            && request->kind == SCRIPT_FRAME_DOCUMENT;
        frame->mute_load = request != NULL && request->mute;
        if (!tilefinch_url_origin(resolved_url, frame->src_origin,
                                  sizeof(frame->src_origin)))
            frame->src_origin[0] = '\0';
        snprintf(frame->parent_url, sizeof(frame->parent_url), "%s",
                 parent_url);
        frame->element = node;
        frame->parent_runtime = parent_runtime;
        frame->parent_frame_slot_plus_one = parent_frame_slot_plus_one;
        frame->parent_handle = parent_handle;
        frame->sandbox_flags = sandbox_flags;
        frame->opaque_origin = (request != NULL && request->opaque)
            || (frame->local && container != NULL && container->opaque_origin)
            || !tilefinch_frame_sandbox_allows(
                sandbox_flags, TILEFINCH_SANDBOX_ALLOW_SAME_ORIGIN);
        NavigationFrame *parent_frame = navigation_frame_parent(
            session, frame);
        const char *initiator_referrer_policy = parent_frame == NULL
            ? session->page.referrer_policy
            : parent_frame->referrer_policy;
        if (request != NULL && request->own) {
            initiator_referrer_policy = tilefinch_referrer_policy_name(
                request->own_referrer_policy);
            if (initiator_referrer_policy == NULL)
                initiator_referrer_policy = "no-referrer";
        } else if (node != NULL) {
            size_t attr_policy_length = 0;
            const char *attr_policy = document_attribute(
                node, "referrerpolicy", &attr_policy_length);
            if (attr_policy != NULL && attr_policy_length != 0) {
                uint8_t code = tilefinch_referrer_policy_code(
                    attr_policy, attr_policy_length, false);
                const char *named = code == 0 ? NULL
                    : tilefinch_referrer_policy_name(code);
                if (named != NULL) initiator_referrer_policy = named;
            }
        }
        snprintf(frame->referrer_policy, sizeof(frame->referrer_policy),
                 "%s", initiator_referrer_policy);
        if (session->next_frame_lifecycle_generation != UINT64_MAX) {
            session->next_frame_lifecycle_generation++;
        }
        frame->lifecycle_generation =
            session->next_frame_lifecycle_generation;
        if (frame->local) {
            /* Commits with the finished fetches (navigation_progress_frames),
               outside this walk. */
            frame->fetch_started_us = navigation_now_us();
            frame->fetch_pending = true;
            continue;
        }
        if (session->page.resource_scheduler == NULL) {
            session->frames_failed++;
            if (!navigation_dispatch_frame_setup_error(
                    session, parent_runtime,
                    parent_frame_slot_plus_one, node, &realm_retired)) {
                return false;
            }
            if (realm_retired) return true;
            continue;
        }
        char cached_hint_tokens[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
        char cached_hint_origin[BROWSER_ORIGIN_LIMIT] = {0};
        TilefinchRequestContext frame_hint_context = {
            .target_url = frame->url,
            .initiator_url = session->page.document_url,
            .top_level_url = session->page.document_url,
            .method = "GET",
            .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
            .credentials = TILEFINCH_CREDENTIALS_OMIT,
            .destination = TILEFINCH_DESTINATION_FRAME
        };
        if (tilefinch_request_same_site(&frame_hint_context)) {
            (void) browser_session_client_hints_get(
                session->browser_session, frame->url,
                cached_hint_tokens, sizeof(cached_hint_tokens),
                cached_hint_origin, sizeof(cached_hint_origin));
        }
        if (frame->fetch_started_us == 0) {
            frame->fetch_started_us = navigation_now_us();
        }
        frame->fetch_request_id = navigation_enqueue_frame_fetch(
            session, frame,
            cached_hint_tokens[0] == '\0' ? NULL : cached_hint_tokens,
            cached_hint_origin[0] == '\0' ? NULL : cached_hint_origin);
        frame->fetch_pending = frame->fetch_request_id != 0;
        char parent_origin[NAVIGATION_URL_LIMIT] = {0};
        char child_origin[NAVIGATION_URL_LIMIT] = {0};
        bool same_origin = url_origin(parent_url, parent_origin,
                                      sizeof(parent_origin))
            && url_origin(frame->url, child_origin, sizeof(child_origin))
            && strcmp(parent_origin, child_origin) == 0
            && !frame->opaque_origin;
        if (!script_runtime_set_frame_window_state(
                parent_runtime, frame->parent_handle, true,
                same_origin, frame->opaque_origin, frame->url,
                false,
                navigation_frame_parent_result(session, frame))) {
            return navigation_contain_frame_setup_failure(
                session, parent_runtime, parent_frame_slot_plus_one, frame);
        }
        if (!frame->fetch_pending) {
            session->frames_failed++;
            if (!navigation_dispatch_frame_setup_error(
                    session, parent_runtime,
                    parent_frame_slot_plus_one, node, &realm_retired)) {
                return false;
            }
            if (realm_retired) return true;
        }
    }
    if (navigation_deliver_frame_messages(session)) return true;
    /* As at the runtime pump's own delivery point: a realm out of heap is
       retired with the page kept, anything else stays a failure. */
    if (session->page.runtime == NULL) return false;
    bool frames_refused = navigation_stop_exhausted_frame_realms(session);
    if (navigation_retire_exhausted_page_realm(session, "messages")
            == NAVIGATION_SCRIPT_MEMORY_UNREFUSED && !frames_refused)
        return false;
    session->performance.frame_message_soft_failures++;
    return true;
}

bool navigation_load_frames(NavigationSession *session,
                                   const char *parent_url)
{
    if (session == NULL || session->page.runtime == NULL
        || parent_url == NULL) return true;
    /* A retired frame can make room after its owner's last scan. Wake one
       refused element per turn, never a completed request. */
    for (size_t j = 0; j < session->page.frame_source_capacity; j++) {
        NavigationFrameSource *entry = &session->page.frame_sources[j];
        if (entry->state != FRAME_SOURCE_WAITING_FOR_SLOT) continue;
        NavigationFrame *spare;
        if (!navigation_frame_room(session, &spare)) break;
        entry->state = FRAME_SOURCE_CHANGED;
        navigation_rescan_frames(session, entry->owner);
        break;
    }
    /* Discovery walks a whole document. Gate each context on its
       connected-mutation generation so a steady runtime tick that mutated
       nothing pays one comparison instead of a bounded DOM traversal per
       context. The stored value is generation + 1: zero means "never
       walked", so the first pass after commit always runs; a src change or a
       script-inserted iframe bumps the generation, and parser-appended frames
       change the node count, either of which re-runs it. */
    uint64_t observed = session->page.document.content_generation + 1u;
    size_t observed_nodes = session->page.document.node_count;
    if (session->page.frame_discovery_generation != observed
        || session->page.frame_discovery_node_count != observed_nodes
        || script_runtime_frame_navigations_wait(session->page.runtime)) {
        script_runtime_offer_frame_navigations(session->page.runtime);
        if (!navigation_load_frames_for_context(
                session, session->page.runtime, &session->page.document,
                parent_url, 0)) return false;
        /* What is left names no frame of the document. */
        script_runtime_drop_frame_navigations(session->page.runtime, true);
        session->page.frame_discovery_generation = observed;
        session->page.frame_discovery_node_count = observed_nodes;
    }
    /* frame_count may grow while walking. Each newly completed child is
       considered exactly once per outer runtime tick, and the fixed table
       supplies the nesting/depth bound. */
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (frame->retired || !frame->loaded || frame->runtime == NULL) {
            continue;
        }
        uint64_t frame_observed = frame->document.content_generation + 1u;
        size_t frame_observed_nodes = frame->document.node_count;
        if (frame->discovery_generation == frame_observed
            && frame->discovery_node_count == frame_observed_nodes
            && !script_runtime_frame_navigations_wait(frame->runtime))
            continue;
        script_runtime_offer_frame_navigations(frame->runtime);
        if (!navigation_load_frames_for_context(
                session, frame->runtime, &frame->document, frame->url,
                i + 1u)) return false;
        script_runtime_drop_frame_navigations(frame->runtime, true);
        frame->discovery_generation = frame_observed;
        frame->discovery_node_count = frame_observed_nodes;
    }
    return true;
}

static bool navigation_frame_presentation_dimensions(
    const NavigationSession *session, const NavigationFrame *frame,
    int *width, int *height)
{
    if (session == NULL || frame == NULL || frame->element == NULL
        || width == NULL || height == NULL) return false;
    int frame_width = 300;
    int frame_height = 150;
    const LayoutDocument *parent_layout = navigation_frame_parent_layout(
        (NavigationSession *) session, frame);
    const LayoutNodeBox *box = parent_layout == NULL ? NULL
        : layout_box_for_node(parent_layout, frame->element);
    if (box != NULL) {
        /* An inline frame's content size leaves its padding out; that of a
           block may not. */
        if (box->client_width > 0) frame_width = box->client_width;
        else if (box->content_width > 0) frame_width = box->content_width;
        else if (box->width > 0) frame_width = box->width;
        if (box->client_height > 0) frame_height = box->client_height;
        else if (box->content_height > 0) frame_height = box->content_height;
        else if (box->height > 0) frame_height = box->height;
        if (box->content_width > 0 && box->content_width < frame_width)
            frame_width = box->content_width;
        if (box->content_height > 0 && box->content_height < frame_height)
            frame_height = box->content_height;
        /* The document fills the box inside the padding, which is where the
           frame's last picture stands. */
        for (size_t i = box->command_start;
             i < box->command_end && i < parent_layout->count; i++) {
            const DrawCommand *command = &parent_layout->commands[i];
            if (command->type != DRAW_IMAGE || command->image == NULL
                || command->image->node != frame->element
                || command->image_fit != LAYOUT_IMAGE_FIT_STRETCH) continue;
            if (command->width > 0 && command->width < frame_width)
                frame_width = command->width;
            if (command->height > 0 && command->height < frame_height)
                frame_height = command->height;
            break;
        }
    }
    int maximum_width = session->viewport.css_width > 0
        ? session->viewport.css_width : 480;
    int maximum_height = session->viewport.css_height > 0
        ? session->viewport.css_height : 272;
    if (frame_width > maximum_width) frame_width = maximum_width;
    if (frame_height > maximum_height) frame_height = maximum_height;
    if (frame_width < 1 || frame_height < 1) return false;
    *width = frame_width;
    *height = frame_height;
    return true;
}

/* Whether the frame's element is laid out nowhere: its parent's layout is
   complete (not provisional, not empty) and holds no box for it, as for a
   display:none frame or one under a display:none ancestor. An incomplete or
   missing parent layout cannot tell, and counts as shown. */
static bool navigation_frame_element_hidden(
    NavigationSession *session, const NavigationFrame *frame)
{
    const LayoutDocument *parent_layout =
        navigation_frame_parent_layout(session, frame);
    return parent_layout != NULL && parent_layout->node_box_count != 0
        && parent_layout->content_limit_y == 0
        && layout_box_for_node(parent_layout, frame->element) == NULL;
}

/* A child document's author style and images, loaded as the top-level
   page's are: its stylesheets (and their imports) through the frame's own
   response ledger, its images into the frame's table, under the page's
   limits and the child document's CSP, with the top-level page as the
   site for cookies. A frame that links no stylesheet, or whose sheets fail
   to load, keeps its inline styles. Eager child images may drive script
   initialization even when the parent doesn't paint the frame. */
static bool navigation_frame_build_style(
    NavigationSession *session, NavigationFrame *frame, Stylesheet *sheet,
    const ViewportContext *viewport)
{
    char base_url[NAVIGATION_URL_LIMIT];
    bool external = session->external_resources_enabled
        && navigation_document_resource_base(
               &frame->document, frame->url, base_url);
    lxb_dom_node_t *root = lxb_dom_interface_node(frame->document.html);
    for (lxb_dom_node_t *node = root; external
             && frame->stylesheet_resources == NULL && node != NULL;) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node_name_is(node, "link"))
            frame->stylesheet_resources = budget_calloc_category(
                session->budget, BUDGET_CATEGORY_STYLE, 1u,
                sizeof(*frame->stylesheet_resources));
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    bool styled = false;
    if (external && frame->stylesheet_resources != NULL) {
        ExternalStylesheetStats stats;
        frame->stylesheet_resources->top_level_url =
            session->page.document_url;
        styled = stylesheet_build_context_deferred(
                sheet, session->budget, &frame->document, viewport)
            && stylesheets_load_external_tracked_with_origin_context(
                &frame->document, sheet, session->budget, base_url,
                frame->url, frame->referrer_policy, frame->opaque_origin,
                session->maximum_stylesheets,
                session->maximum_stylesheet_bytes,
                session->maximum_stylesheet_file_bytes,
                session->resource_timeout_ms,
                session->page.resource_scheduler, session->browser_session,
                frame->stylesheet_resources, &stats);
        if (!styled) {
            stylesheet_destroy(sheet);
            memset(sheet, 0, sizeof(*sheet));
        }
    }
    if (!styled && !stylesheet_build_context(
            sheet, session->budget, &frame->document, viewport))
        return false;
    if (external) {
        /* A failed <img> source can give up its slot without discarding
           live backgrounds or compacting the retained image table. */
        images_discard_stale_failures(&frame->images, sheet,
                                      session->maximum_images);
        /* Retire an old loaded source before admitting its replacement. */
        for (size_t i = 0; i < frame->images.count; i++) {
            const ImageResource *item = &frame->images.items[i];
            lxb_dom_node_t *node = item->node;
            if (item->is_mask || item->is_background
                || item->pseudo != PSEUDO_NONE || item->adopted_surface
                || item->source_hash == 0
                || !document_node_is_tag(node, LXB_TAG_IMG)
                || image_resource_source_current(sheet, item)) continue;
            /* The visible snapshot's list loses its pointers into a table
               about to be renumbered: a refused refresh keeps that list. */
            static const ImageResources no_images;
            if (frame->presentation != NULL)
                (void) layout_rebind_image_resources(
                    &frame->presentation->layout,
                    (uintptr_t) frame->images.items, frame->images.count,
                    &no_images);
            images_discard_nodes(&frame->images, &node, 1u,
                                 session->maximum_images);
            i = (size_t) -1;
        }
        frame->images.top_level_url = session->page.document_url;
        (void) images_load_external_with_origin_context(
            &frame->document, sheet, &frame->images, session->budget,
            base_url, frame->url, frame->referrer_policy,
            frame->opaque_origin,
            session->maximum_images, session->maximum_image_bytes,
            session->maximum_image_file_bytes,
            session->maximum_decoded_image_bytes,
            session->resource_timeout_ms, session->page.resource_scheduler,
            session->browser_session);
    }
    return true;
}

/* A visible layout borrows the entries of the image table: when a snapshot
   takes the table past what it holds, both move together. */
static bool navigation_frame_snapshot_room(NavigationSession *session,
                                           NavigationFrame *frame,
                                           ImageResources *images)
{
    if (images->count < images->capacity
        || images_find_node(images, frame->element) != NULL) return true;
    NavigationFrame *parent = navigation_frame_parent(session, frame);
    if (parent == NULL) navigation_bind_page_images_moved(session);
    else navigation_bind_frame_images_moved(parent);
    return images_reserve_capacity(images, session->budget,
                                   images->count + NAVIGATION_FRAME_UNASKED);
}

/* Build one bounded visual snapshot of a child browsing context. The child
   DOM and its control nodes stay inside NavigationFrame; the parent receives
   only opaque pixels attached to the iframe element. This is deliberately a
   mutation-triggered operation rather than a heartbeat repaint. */
static bool navigation_refresh_frame_presentation(
    NavigationSession *session, NavigationFrame *frame)
{
    /* A frame without a realm (lazy_realm, or one stopped at its memory
       limit) is drawn all the same: nothing can mutate its document, so its
       snapshot goes stale only when the parent resizes the iframe. */
    if (session == NULL || frame == NULL
        || !navigation_frame_presentable(frame)
        || frame->document.html == NULL || frame->element == NULL
        || session->images != &session->page.images) return false;
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->refuse_next_frame_presentation) {
        tilefinch_test_faults()->refuse_next_frame_presentation = false;
        return false;
    }
#endif
    int width = 0, height = 0;
    if (!navigation_frame_presentation_dimensions(
            session, frame, &width, &height)) return false;
    if ((size_t) width > SIZE_MAX / (size_t) height) return false;
    size_t pixels = (size_t) width * (size_t) height;
    if (pixels > SIZE_MAX / 4u) return false;

    NavigationFramePresentation *fresh = budget_calloc(
        session->budget, 1u, sizeof(*fresh));
    if (fresh == NULL) return false;
    fresh->width = width;
    fresh->height = height;
    ViewportContext viewport;
    int device_width = session->viewport.device_width > 0
        ? session->viewport.device_width : 480;
    int device_height = session->viewport.device_height > 0
        ? session->viewport.device_height : 272;
    /* Nested browsing-context snapshots may be attached after this layout is
       committed. Reserve the complete bounded frame capacity first so the
       ImageResource table cannot relocate underneath retained paint data. */
    /* The snapshot is an image in the parent's CSS pixels: one child CSS
       pixel per snapshot pixel, and the parent's own scale applies when it
       draws the image. Using the physical display as the child's device
       made every frame narrower than the screen paint at display/frame
       scale (1.6x for Turnstile's 300px widget) and crop. Its device-*
       media features still describe the screen, as its script's do. */
    /* Loading the frame's images may move that table: the current
       snapshot's display list follows it. */
    navigation_bind_frame_images_moved(frame);
    /* A hidden frame keeps its layout (the child's script sees the same
       viewport and geometry), but drawing pixels nothing shows would cost
       the 4-byte surface the parent's image table keeps (0.18 MB at the
       300x150 default).
       Whether it is hidden reads only the parent's layout. */
    bool hidden = navigation_frame_element_hidden(session, frame);
    bool okay = images_reserve_capacity(
            &frame->images, session->budget, NAVIGATION_FRAME_UNASKED)
        && viewport_context_init(&viewport, width, height, width, height);
    viewport.screen_width = device_width;
    viewport.screen_height = device_height;
    okay = okay
        && navigation_frame_build_style(
            session, frame, &fresh->stylesheet, &viewport)
        && images_reserve_capacity(
            &frame->images, session->budget,
            frame->images.count + NAVIGATION_FRAME_UNASKED);
    okay = okay
        && layout_build_context(
            &fresh->layout, session->budget, &frame->document,
            &fresh->stylesheet, session->fonts, &frame->images, &viewport);

    fresh->hidden = okay && hidden;
#if defined(TILEFINCH_FRAME_LITE)
    if (fresh->hidden) tilefinch_frame_lite_counters.hidden_snapshots_skipped++;
#endif
    uint16_t *rgb565 = NULL;
    unsigned char *rgba = NULL;
    TileCache cache = {0};
    if (okay && !fresh->hidden) {
        rgb565 = budget_malloc_category(
            session->budget, BUDGET_CATEGORY_RENDER,
            pixels * sizeof(*rgb565));
        rgba = budget_malloc_category(
            session->budget, BUDGET_CATEGORY_RESOURCE, pixels * 4u);
        okay = rgb565 != NULL && rgba != NULL
            && tile_cache_init(&cache, session->budget, &fresh->layout, 2u)
            && tile_cache_set_frame(&cache, rgb565, pixels)
            && tile_cache_render_frame(
                &cache, 0, width, height, NULL);
    }
    if (okay && !fresh->hidden) {
        for (size_t i = 0; i < pixels; i++) {
            unsigned red = tilefinch_rgb565_red_code(rgb565[i]);
            unsigned green = tilefinch_rgb565_green_code(rgb565[i]);
            unsigned blue = tilefinch_rgb565_blue_code(rgb565[i]);
            rgba[i * 4u] = (unsigned char) ((red << 3) | (red >> 2));
            rgba[i * 4u + 1u] =
                (unsigned char) ((green << 2) | (green >> 4));
            rgba[i * 4u + 2u] =
                (unsigned char) ((blue << 3) | (blue >> 2));
            rgba[i * 4u + 3u] = 255u;
        }
        ImageResources *parent_images = navigation_frame_parent_images(
            session, frame);
        okay = parent_images != NULL
            && navigation_frame_snapshot_room(session, frame, parent_images)
            && images_replace_with_decoded_surface(
            parent_images, session->budget, frame->element,
            rgba, width, height);
    }
    tile_cache_destroy(&cache);
    budget_free(session->budget, rgb565);
    if (!okay) {
        budget_free(session->budget, rgba);
        layout_destroy(&fresh->layout);
        stylesheet_destroy(&fresh->stylesheet);
        budget_free(session->budget, fresh);
        return false;
    }
    /* Ownership of rgba transferred to ImageResources. Mark the opaque
       browsing-context snapshot as cross-origin defensively even though the
       canvas bridge does not admit iframe elements as image sources. */
    ImageResources *parent_images = navigation_frame_parent_images(
        session, frame);
    for (size_t i = 0; parent_images != NULL
                       && i < parent_images->count; i++) {
        ImageResource *resource = &parent_images->items[i];
        if (resource->node == frame->element && !resource->is_mask
            && !resource->is_background) resource->cross_origin = true;
    }

    NavigationFramePresentation *retired = frame->presentation;
    frame->presentation = fresh;
    if (retired != NULL)
        layout_transfer_scroll_state(&retired->layout, &fresh->layout);
    script_runtime_set_node_retirement_callback(
        frame->runtime, navigation_frame_presentation_note_retired, fresh);
    /* A child browsing context owns the iframe's CSS viewport while screen
       continues to describe the physical display. Publish the new realm
       dimensions only after the replacement snapshot succeeds so a refused
       refresh cannot pair an old layout with new viewport globals. */
    script_runtime_set_viewport(
        frame->runtime, width, height, device_width, device_height);
    script_runtime_set_stylesheet(
        frame->runtime, &frame->presentation->stylesheet);
    script_runtime_set_layout(
        frame->runtime, &frame->presentation->layout, height);
    /* A resized child needs the same deferred notification as the main
       viewport. Never announce the initial snapshot or a refused resize. */
    if (retired && (retired->width != width || retired->height != height))
        script_runtime_notify_viewport_changed(frame->runtime);
    (void) script_runtime_consume_relayout(frame->runtime);
    if (retired != NULL) {
        layout_destroy(&retired->layout);
        stylesheet_destroy(&retired->stylesheet);
        budget_free(session->budget, retired);
    }
    /* No pixels changed: the parent's layout has nothing to acquire. */
    if (fresh->hidden) return true;
    /* The immediate parent layout must acquire the new DRAW_IMAGE command.
       A nested snapshot is then propagated outward one bounded frame at a
       time; the top-level page alone publishes final damage. */
    NavigationFrame *parent = navigation_frame_parent(session, frame);
    if (parent)
        return navigation_refresh_frame_presentation_or_defer(session, parent);
    size_t generation = session->incremental_relayouts;
    if (!navigation_relayout(session)) return false;
    if (session->incremental_relayouts == generation)
        navigation_publish_layout(session);
    navigation_damage_frame_snapshot(
        session, images_find_node(&session->page.images, frame->element));
    navigation_owe_damage(session);
    return true;
}

/* A child mutation has already committed before its opaque snapshot is
   rebuilt. Refusing the bounded layout/render allocation is therefore a
   deferrable publication failure while the owning page remains live. Keep
   the dirty bit latched so a later owner tick retries instead of leaving the
   old child pixels permanently published. */
bool navigation_refresh_frame_presentation_or_defer(
    NavigationSession *session, NavigationFrame *frame)
{
    if (session == NULL || frame == NULL) return false;
    frame->presentation_dirty = false;
    if (navigation_refresh_frame_presentation(session, frame)) return true;
    if (!session->page.loaded) return false;
    frame->presentation_dirty = true;
    return true;
}

#ifdef TILEFINCH_TEST_FAULTS
void navigation_test_refuse_next_frame_presentation(void)
{
    tilefinch_test_faults()->refuse_next_frame_presentation = true;
}

bool navigation_test_refresh_frame_presentation(
    NavigationSession *session, NavigationFrame *frame)
{
    return navigation_refresh_frame_presentation(session, frame);
}

bool navigation_test_frame_presentation(const NavigationFrame *frame,
                                        int *width, int *height,
                                        bool *hidden)
{
    if (frame == NULL || frame->presentation == NULL) return false;
    if (width != NULL) *width = frame->presentation->width;
    if (height != NULL) *height = frame->presentation->height;
    if (hidden != NULL) *hidden = frame->presentation->hidden;
    return true;
}
#endif

static bool navigation_install_frame_capability_trace(
    NavigationFrame *frame)
{
    if (frame == NULL || frame->runtime == NULL) return false;
    static const char trace_setup[] =
        "(()=>{const seen=new Map(),missing=new Set(),traced=new WeakMap(),rawByProxy=new WeakMap();"
        "globalThis.__tilefinchCapabilityTrace={seen,missing};"
        "const record=name=>seen.set(name,(seen.get(name)||0)+1),raw=value=>rawByProxy.get(value)||value,rawArgs=args=>args.map(raw),traceObject=(target,label,depth=1)=>{"
        "if(target===null||(typeof target!=='object'&&typeof target!=='function'))return target;if(rawByProxy.has(target)||traced.has(target))return rawByProxy.has(target)?target:traced.get(target);const proxy=new Proxy(target,{"
        "get(object,key){let name=label;if(typeof key!=='symbol'){name=label+'.'+String(key);record(name);if(!(key in object))missing.add(name);}const descriptor=Reflect.getOwnPropertyDescriptor(object,key);if(descriptor&&Object.prototype.hasOwnProperty.call(descriptor,'value')&&!descriptor.configurable&&!descriptor.writable)return descriptor.value;const value=Reflect.get(object,key,object);return depth===0&&typeof value!=='function'?value:traceObject(value,name,Math.max(0,depth-1));},"
        "set(object,key,value){if(typeof key!=='symbol'){const name=label+'.'+String(key)+'=';record(name);if(!(key in object))missing.add(name);}return Reflect.set(object,key,raw(value),object);},"
        "apply(target,thisArg,args){const name='call:'+label;record(name);return Reflect.apply(target,raw(thisArg),rawArgs(args));},"
        "construct(target,args,newTarget){const name='new:'+label;record(name);return Reflect.construct(target,rawArgs(args),raw(newTarget));}});traced.set(target,proxy);rawByProxy.set(proxy,target);return proxy;};"
        /* Do not proxy document here. DOM bootstrap bookkeeping performs
           thousands of private-property probes while a challenge builds
           its shadow tree; tracing those probes both hides the useful
           browser-capability signal and can make the validation run hit
           its heap ceiling. The objects below are the standards surfaces
           this diagnostic is intended to inventory. */
        "for(const name of ['performance','screen','history'])if(globalThis[name])globalThis[name]=traceObject(globalThis[name],name);"
        "for(const name of ['XMLHttpRequest','PerformanceObserver','Blob','URL','Worker','MutationObserver'])if(typeof globalThis[name]==='function')globalThis[name]=traceObject(globalThis[name],name);})();";
    return script_runtime_evaluate_diagnostic(
        frame->runtime, trace_setup, "<frame-capability-trace>",
        &frame->script_result);
}

#if !defined(__PSP__)
bool navigation_test_install_frame_capability_trace(
    NavigationFrame *frame)
{
    return navigation_install_frame_capability_trace(frame);
}
#endif

/* A frame with no completed scripts may be rebuilt from its kept response.
   Once a script has completed, its realm and document must be kept so its
   external effects are not repeated when the answer arrives. */
static bool navigation_frame_hold_heavy(NavigationSession *session,
                                        NavigationFrame *frame,
                                        size_t held_bytes)
{
    frame->fetch_pending = false;
    frame->loaded = false;
    frame->heavy_held = true;
    frame->heavy_held_bytes = held_bytes;
    if (!script_runtime_heavy_frame_replay_safe(frame->runtime)) return true;
    navigation_drop_frame_messages(session, frame);
    navigation_frame_release_document(session, frame);
    if (frame->local && !frame->opaque_origin) return true;
    /* As at discovery: the container's browsing context has no document
       yet. */
    char parent_origin[NAVIGATION_URL_LIMIT] = {0};
    char child_origin[NAVIGATION_URL_LIMIT] = {0};
    bool same_origin = url_origin(frame->parent_url, parent_origin,
                                  sizeof(parent_origin))
        && url_origin(frame->url, child_origin, sizeof(child_origin))
        && strcmp(parent_origin, child_origin) == 0
        && !frame->opaque_origin;
    (void) script_runtime_set_frame_window_state(
        frame->parent_runtime, frame->parent_handle, true, same_origin,
        frame->opaque_origin, frame->url, false,
        navigation_frame_parent_result(session, frame));
    return true;
}

/* A frame's response kept for the page's frame answer is at most this
   large (navigation_complete_frame): a bot check's or sign-in frame's
   document is a few KiB (DataDome's captcha frame on etsy and nytimes:
   under 10 KiB). A larger frame loads as before, its big parser scripts
   running unasked, rather than holding its whole document through its
   scripts' run. */
#define NAVIGATION_HEAVY_FRAME_KEEP_BYTES (64u * 1024u)

static bool navigation_finish_frame(NavigationSession *session,
                                    NavigationFrame *frame, bool ok,
                                    bool parent_state_oom)
{
    navigation_frame_drop_heavy_hold(frame);
    budget_free(session->budget, frame->request);
    frame->request = NULL;
    bool mute = frame->mute_load;
    if (!ok && navigation_retire_failed_document_refresh(
            session, frame->runtime)) return false;
    if (!ok) {
        session->frames_failed++;
        ScriptRuntime *parent_runtime = frame->parent_runtime;
        size_t parent_slot_plus_one = frame->parent_frame_slot_plus_one;
        lxb_dom_node_t *element = frame->element;
        size_t before = script_runtime_heap_rejections(parent_runtime);
        bool state_ok = navigation_retire_frame_tree(
            session, frame, "iframe load failed", FRAME_CLOSE_PROXY);
        parent_state_oom |= !state_ok
            && script_runtime_heap_rejections(parent_runtime) > before;
        if (!state_ok || parent_state_oom) {
            if (navigation_retire_failed_document_refresh(
                    session, parent_runtime)) return false;
            if (parent_slot_plus_one == 0
                && navigation_retire_exhausted_page_realm(
                       session, "frame-state")
                       == NAVIGATION_SCRIPT_MEMORY_STOPPED)
                return true;
        }
        bool realm_retired = false;
        return navigation_dispatch_frame_setup_error(
            session, parent_runtime, parent_slot_plus_one, element,
            &realm_retired);
    }
    frame->loaded = true;
    session->frames_loaded++;
    (void) navigation_stop_exhausted_frame_realm(session, frame);
    (void) script_runtime_trim_pool(frame->runtime);
    if (!navigation_refresh_frame_presentation_or_defer(
            session, frame)) return false;
    if (tilefinch_trace_js_roots()) {
        script_runtime_report_roots(frame->runtime, stderr, "frame-loaded",
                                    "child", frame->parent_handle);
    }
    bool realm_retired = false;
    return mute || navigation_dispatch_frame_event_contained(
        session, frame->parent_runtime,
        frame->parent_frame_slot_plus_one,
        frame->element, "load", &realm_retired);
}

/* Turns a response that is no markup into the page a browser shows for it:
   plain text as written, a picture by itself. False when memory refuses. */
static bool navigation_frame_show_as_document(NavigationSession *session,
                                              FetchResult *fetch,
                                              const char *url)
{
    const char *type = fetch->content_type;
    bool picture = strncasecmp(type, "image/", 6) == 0
        && strncasecmp(type, "image/svg", 9) != 0;
    bool text = strncasecmp(type, "text/", 5) == 0
        ? strncasecmp(type + 5, "html", 4) != 0
              && strncasecmp(type + 5, "xml", 3) != 0
        : strncasecmp(type, "application/json", 16) == 0
              || strncasecmp(type, "application/javascript", 22) == 0;
    if (!picture && !text) return true;
    const char *open = picture ? "<body style=margin:0><img src=\""
        : "<pre style=\"word-wrap:break-word;white-space:pre-wrap\">";
    const char *from = picture ? url : (const char *) fetch->data;
    size_t length = picture ? strlen(url) : fetch->length;
    size_t size = strlen(open) + length + 3u;
    for (size_t i = 0; i < length; i++)
        if (from[i] == '<' || from[i] == '&' || from[i] == '"') size += 5u;
    char *markup = budget_malloc(session->budget, size);
    if (markup == NULL) return false;
    size_t at = strlen(open);
    memcpy(markup, open, at);
    for (size_t i = 0; i < length; i++) {
        const char *escaped = from[i] == '<' ? "&lt;"
            : from[i] == '&' ? "&amp;" : from[i] == '"' ? "&#34;" : NULL;
        if (escaped == NULL) {
            markup[at++] = from[i];
        } else {
            size_t escaped_length = strlen(escaped);
            memcpy(markup + at, escaped, escaped_length);
            at += escaped_length;
        }
    }
    if (picture) {
        memcpy(markup + at, "\">", 2);
        at += 2u;
    }
    markup[at] = '\0';
    budget_free(session->budget, fetch->data);
    fetch->data = (void *) markup;
    fetch->length = at;
    fetch->capacity = size;
    return true;
}

/* RESUMED: a frame with no prior scripts loads from its kept response;
   a frame with completed scripts resumes its live realm in place. */
static bool navigation_complete_frame_response(NavigationSession *session,
                                               NavigationFrame *frame,
                                               bool fetched_ok,
                                               FetchResult *fetch,
                                               bool resumed)
{
    uint64_t response_completed_us = navigation_now_us();
    ScriptNavigationTiming navigation_timing = navigation_timing_from_fetch(
        frame->fetch_started_us, response_completed_us, 0, fetch);
    char navigation_content_type[sizeof(fetch->content_type)];
    snprintf(navigation_content_type, sizeof(navigation_content_type), "%s",
             fetch->content_type);
    navigation_timing.content_type = navigation_content_type;
    /* The scheduler has transferred this response. Clear its token before
       completion can start a retry or re-enter through the parent realm. */
    frame->fetch_pending = false;
    frame->fetch_request_id = 0;
    frame->http_status = fetch->status_code;
    snprintf(frame->server, sizeof(frame->server), "%s", fetch->server);
    snprintf(frame->cf_ray, sizeof(frame->cf_ray), "%s", fetch->cf_ray);
    char request_referrer_policy[sizeof(frame->referrer_policy)];
    snprintf(request_referrer_policy, sizeof(request_referrer_policy), "%s",
             frame->referrer_policy);
    char response_referrer_policy[sizeof(frame->referrer_policy)];
    snprintf(response_referrer_policy, sizeof(response_referrer_policy),
             "%s", frame->referrer_policy);
    bool referrer_policy_header_present = false;
    if (!frame->local
        && !fetch_response_referrer_policy(
            fetch, &referrer_policy_header_present,
            response_referrer_policy)) {
        /* A live/v9 result carries this policy outside the bounded ordinary
           header snapshot. Corrupt direct metadata is a response failure,
           not permission to fall back to a possibly truncated field list. */
        fetched_ok = false;
        response_referrer_policy[0] = '\0';
    }
    /* Such a document's stand-in address is no referrer. */
    if (frame->local && frame->request->opaque
        && frame->request->kind == SCRIPT_FRAME_DOCUMENT)
        snprintf(response_referrer_policy, sizeof(response_referrer_policy),
                 "no-referrer");
    TilefinchRequestContext request_context =
        navigation_frame_request_context(session, frame);
    if (fetched_ok && !resumed && !frame->local) {
        navigation_accept_response_cookies(
            session->browser_session, &request_context, fetch,
            fetch->effective_url[0] == '\0'
                ? frame->url : fetch->effective_url);
    }
    const char *effective = fetch->effective_url[0] == '\0'
        ? frame->url : fetch->effective_url;
    /* Provider-owned pages are native top-level surfaces, not executable
       embedded service applications. Cookies above still honor HTTP policy. */
    if (!frame->local && site_adapter_handles_navigation("GET", effective))
        fetched_ok = false;
    char document_referrer[NAVIGATION_URL_LIMIT] = {0};
    /* A non-serializable initiator (for example a local about: document)
       produces an empty Document.referrer; it does not invalidate an
       otherwise admitted and successfully fetched child response. */
    (void) fetch_compute_referrer(
        navigation_frame_initiator(frame), effective, request_referrer_policy,
        document_referrer, sizeof(document_referrer));
    TilefinchRequestContext top_hint_context = {
        .target_url = effective,
        .initiator_url = session->page.document_url,
        .top_level_url = session->page.document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_OMIT,
        .destination = TILEFINCH_DESTINATION_FRAME
    };
    bool top_level_hint_eligible = !frame->local
        && tilefinch_request_same_site(&top_hint_context);
    char prior_hints[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
    char prior_hint_origin[BROWSER_ORIGIN_LIMIT] = {0};
    char accepted_hints[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
    char accepted_critical[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
    if (top_level_hint_eligible) {
        (void) browser_session_client_hints_get(
            session->browser_session, effective,
            prior_hints, sizeof(prior_hints),
            prior_hint_origin, sizeof(prior_hint_origin));
    }
    bool hints_valid = fetched_ok && top_level_hint_eligible
        && fetch_accepted_critical_client_hints(
               fetch->accept_ch, fetch->accept_ch,
               accepted_hints, sizeof(accepted_hints));
    bool critical_valid = fetched_ok && top_level_hint_eligible
        && fetch_accepted_critical_client_hints(
               fetch->accept_ch, fetch->critical_ch,
               accepted_critical, sizeof(accepted_critical));
    bool retry_client_hints = fetched_ok
        && !frame->client_hint_retried && !navigation_frame_posts(frame)
        && tilefinch_url_potentially_trustworthy(effective)
        && critical_valid && accepted_critical[0] != '\0'
        && !fetch_client_hint_tokens_cover(
               prior_hints, accepted_critical);
    if (hints_valid && accepted_hints[0] != '\0') {
        (void) browser_session_client_hints_put(
            session->browser_session, effective, accepted_hints);
    }
    if (retry_client_hints) {
        ScriptRuntime *parent_runtime = frame->parent_runtime;
        size_t parent_slot = frame->parent_frame_slot_plus_one;
        lxb_dom_node_t *element = frame->element;
        char retry_url[NAVIGATION_URL_LIMIT];
        if (!tilefinch_url_request_key(effective, retry_url,
                                    sizeof(retry_url))) {
            fetch_result_destroy(fetch);
            (void) navigation_retire_frame_tree(
                session, frame, "critical-ch-retry-failed", FRAME_CLOSE_PROXY);
            session->frames_failed++;
            bool realm_retired = false;
            return navigation_dispatch_frame_setup_error(
                session, parent_runtime, parent_slot, element, &realm_retired);
        }
        char hint_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
        if (!tilefinch_url_origin(retry_url, hint_origin,
                              sizeof(hint_origin))) {
            fetch_result_destroy(fetch);
            (void) navigation_retire_frame_tree(
                session, frame, "critical-ch-retry-failed", FRAME_CLOSE_PROXY);
            session->frames_failed++;
            bool realm_retired = false;
            return navigation_dispatch_frame_setup_error(
                session, parent_runtime, parent_slot, element, &realm_retired);
        }
        /* Critical-CH belongs to the final response origin, not to an earlier
           redirector.  Restart that canonical URL directly so high-entropy
           hints and response-path cookies are sent only to the origin which
           requested them.  parent_url remains the immutable frame initiator
           used for SameSite, Referrer, and Sec-Fetch-Site decisions. */
        snprintf(frame->url, sizeof(frame->url), "%s", retry_url);
        frame->client_hint_retried = true;
        session->client_hint_retries++;
        frame->fetch_request_id = navigation_enqueue_frame_fetch(
            session, frame,
            accepted_hints[0] == '\0' ? accepted_critical : accepted_hints,
            hint_origin);
        fetch_result_destroy(fetch);
        frame->fetch_pending = frame->fetch_request_id != 0;
        if (!frame->fetch_pending) {
            (void) navigation_retire_frame_tree(
                session, frame, "critical-ch-retry-failed", FRAME_CLOSE_PROXY);
            session->frames_failed++;
            bool realm_retired = false;
            return navigation_dispatch_frame_setup_error(
                session, parent_runtime, parent_slot, element, &realm_retired);
        }
        return true;
    }
    snprintf(frame->referrer_policy, sizeof(frame->referrer_policy), "%s",
             response_referrer_policy);
    char final_url[NAVIGATION_URL_LIMIT];
    snprintf(final_url, sizeof(final_url), "%s", effective);
    bool final_same_origin = tilefinch_url_same_origin(
        frame->parent_url, final_url);
    bool exposed_same_origin = final_same_origin && !frame->opaque_origin;
    bool scripts_allowed = tilefinch_frame_sandbox_allows(
        frame->sandbox_flags, TILEFINCH_SANDBOX_ALLOW_SCRIPTS);
    TilefinchContentSecurityPolicy *response_csp = budget_malloc(
        session->budget, sizeof(*response_csp));
    bool security_snapshot_truncated =
        fetch->security.version == FETCH_RESPONSE_SECURITY_METADATA_VERSION
        ? fetch->security.csp_snapshot_state
              == FETCH_SECURITY_FIELD_TRUNCATED
          || fetch->security.frame_policy_snapshot_state
              == FETCH_SECURITY_FIELD_TRUNCATED
        : fetch->response_security_headers_truncated;
    bool response_policy_valid = response_csp != NULL
        && (frame->local || tilefinch_csp_parse_response_headers(
               response_csp, final_url, fetch->response_headers,
               fetch->response_headers_length,
               security_snapshot_truncated));
    if (response_policy_valid && frame->local) {
        /* A document the page made is under the page's policy, whose 'self'
           stays the page. */
        *response_csp = *navigation_frame_parent_csp(
            session, frame->parent_frame_slot_plus_one);
        tilefinch_csp_bind_document_origin(response_csp, frame->parent_url);
    }
    bool embedding_allowed = response_policy_valid;
    if (embedding_allowed && !frame->local) {
        /* Collect the full ancestor chain (mapping opaque-origin ancestors to
           "about:blank") and evaluate via the single framing security gate. */
        const char *ancestor_urls[NAVIGATION_FRAME_LIMIT + 1u];
        size_t ancestor_count = 0;
        const NavigationFrame *ancestor = navigation_frame_parent(session, frame);
        while (ancestor != NULL && ancestor_count < NAVIGATION_FRAME_LIMIT) {
            ancestor_urls[ancestor_count++] = ancestor->opaque_origin
                ? "about:blank" : ancestor->url;
            ancestor = navigation_frame_parent(session, ancestor);
        }
        if (ancestor != NULL) {
            embedding_allowed = false;
        } else {
            const char *top_url = session->page.document_url[0] != '\0'
                ? session->page.document_url : frame->parent_url;
            ancestor_urls[ancestor_count++] = top_url;
            embedding_allowed = tilefinch_security_gate_frame_ancestors_allowed(
                response_csp, final_url, ancestor_urls, ancestor_count,
                fetch->response_headers, fetch->response_headers_length);
        }
    }
    /* An error page is a document like any other, and its frame loads. */
    bool ok = fetched_ok && fetch->status_code >= 200
              && fetch->status_code != 204 && fetch->status_code != 205
              && embedding_allowed
              && navigation_frame_show_as_document(
                     session, fetch, frame->local ? frame->request->url
                                                  : final_url)
              && document_parse_with_transport_encoding(
                     &frame->document, session->budget, fetch->data,
                     fetch->length, 512,
                     tilefinch_encoding_from_content_type(
                         fetch->content_type));
    if (ok) {
        (void) navigation_scan_document_referrer_policy(
            &frame->document, frame->referrer_policy);
        frame->document.content_security_policy = *response_csp;
        if (response_csp->header_present)
            (void) document_nonce_hiding_enable(&frame->document);
        /* The child was parsed whole before any of its scripts run, so its
           head's <meta> policies all apply before the first one. */
        tilefinch_csp_bind_document_origin(
            &frame->document.content_security_policy, final_url);
        (void) document_apply_meta_csp(&frame->document, true);
    }
    budget_free(session->budget, response_csp);
    /* While the page's frame question is open, a small frame document with
       an external classic script keeps its response in case that script
       is big and has to wait for the answer (navigation_frame_hold_heavy):
       only such a script can stop a frame's load. */
    if (ok && scripts_allowed && frame->heavy_response == NULL
        && fetch->length <= NAVIGATION_HEAVY_FRAME_KEEP_BYTES
        && script_runtime_heavy_frames_ask(session->page.runtime)
        && script_document_has_external_classic(&frame->document)) {
        Budget *response_budget = fetch->budget;
        frame->heavy_response = fetch_result_create(response_budget);
        if (frame->heavy_response != NULL) {
            *frame->heavy_response = *fetch;
            memset(fetch, 0, sizeof(*fetch));
            fetch->budget = response_budget;
        }
    }
    fetch_result_destroy(fetch);
    /* Cleanup may free enough heap to succeed or replace the exception text.
       Preserve allocator evidence at the original failed publication. */
    bool parent_state_oom = false;
    if (ok) {
        /* Redirects change both the child document URL and the WindowProxy
           origin boundary. Do not retain the requested URL's permissions. */
        snprintf(frame->url, sizeof(frame->url), "%s", final_url);
        size_t before = script_runtime_heap_rejections(frame->parent_runtime);
        /* The parent made this document and holds its own copy of it. */
        bool parent_keeps = frame->local && !frame->opaque_origin;
        ok = parent_keeps || script_runtime_set_frame_window_state(
            frame->parent_runtime, frame->parent_handle, true,
            exposed_same_origin, frame->opaque_origin, final_url,
            true,
            navigation_frame_parent_result(session, frame));
        parent_state_oom = !ok
            && script_runtime_heap_rejections(frame->parent_runtime) > before;
        /* contentWindow.eval compiles in the parent's runtime but obeys the
           child document's own policy, including any <meta> CSP adopted by
           same-origin srcdoc/blob:/written frames. */
        if (ok) {
            script_runtime_set_frame_dynamic_code(
                frame->parent_runtime, frame->parent_handle,
                tilefinch_csp_allows_dynamic_code(
                    &frame->document.content_security_policy));
        }
    }
    frame->realm_memory_stopped = false;
    /* A realm costs a page megabytes: text and pictures it writes into a
       frame are drawn without one. */
    if (ok && scripts_allowed && frame->local
        && !navigation_frame_document_needs_realm(&frame->document))
        scripts_allowed = false;
#if defined(TILEFINCH_FRAME_LITE)
    /* lazy_realm: a document nothing in which can run script or take a
       press commits as a frame without allow-scripts would. Its parent's
       WindowProxy state above is unchanged (contentWindow.eval compiles in
       the parent's runtime under this document's policy). */
    frame->lite_realm_skipped = false;
    if (ok && scripts_allowed && tilefinch_frame_lite()->lazy_realm
        && !NAVIGATION_TRACES_FRAME_CAPABILITIES(session)
        && !navigation_frame_document_needs_realm(&frame->document)) {
        scripts_allowed = false;
        frame->lite_realm_skipped = true;
        tilefinch_frame_lite_counters.realms_skipped++;
    }
    uint64_t lite_create_started = navigation_now_us();
#endif
    if (ok && scripts_allowed) {
        int frame_width = 0, frame_height = 0;
        ViewportContext frame_viewport;
        ok = navigation_frame_presentation_dimensions(
                session, frame, &frame_width, &frame_height)
            && viewport_context_init(
                &frame_viewport, frame_width, frame_height,
                session->viewport.device_width > 0
                    ? session->viewport.device_width : 480,
                session->viewport.device_height > 0
                    ? session->viewport.device_height : 272);
        if (!ok) {
            frame->runtime = NULL;
        } else {
            frame->runtime = navigation_create_runtime(
                session, &frame->document, frame->url,
                document_referrer, frame->fetch_started_us,
                frame->referrer_policy, true,
                &frame_viewport,
                SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME,
                session->page.fetch_domain,
                NULL, NULL, session->fonts,
                frame->local ? frame->request->url : NULL,
                &frame->script_result);
            script_runtime_inherit_storage_scope(frame->runtime,
                                                 frame->parent_runtime);
            if (frame->runtime != NULL) {
                const char *ancestors[NAVIGATION_FRAME_LIMIT + 1u];
                size_t ancestor_count = 0;
                const NavigationFrame *anc = navigation_frame_parent(session, frame);
                while (anc != NULL && ancestor_count < NAVIGATION_FRAME_LIMIT) {
                    ancestors[ancestor_count++] = anc->opaque_origin
                        ? "about:blank" : anc->url;
                    anc = navigation_frame_parent(session, anc);
                }
                bool chain_ok = false;
                if (anc == NULL) {
                    const char *top_url = session->page.document_url[0] != '\0'
                        ? session->page.document_url : frame->parent_url;
                    ancestors[ancestor_count++] = top_url;
                    chain_ok = tilefinch_security_gate_is_secure_context_chain(
                        frame->opaque_origin ? "about:blank" : frame->url,
                        ancestors, ancestor_count);
                }
                if (!chain_ok)
                    script_runtime_set_ancestors_untrustworthy(
                        frame->runtime, true);
            }
        }
#if defined(TILEFINCH_FRAME_LITE)
        if (frame->runtime != NULL) {
            tilefinch_frame_lite_counters.realms_created++;
            tilefinch_frame_lite_counters.realm_create_us +=
                navigation_now_us() - lite_create_started;
        }
#endif
        if (frame->runtime != NULL && frame->element != NULL) {
            /* The child navigable's name is its container's name. */
            size_t name_length = 0;
            const char *name = document_attribute(frame->element, "name",
                                                  &name_length);
            if (name != NULL)
                (void) script_runtime_set_window_name(
                    frame->runtime, name, name_length);
        }
        /* The bootstrap's freed blocks are not this frame's working set:
           hand them back to the page rather than keep them cached. */
        (void) script_runtime_trim_pool(frame->runtime);
        frame->realm_refusals_seen =
            script_runtime_allocation_refusals(frame->runtime);
        ok = frame->runtime != NULL
            && script_runtime_configure_messaging(
                frame->runtime, true, exposed_same_origin,
                frame->opaque_origin,
                frame->parent_frame_slot_plus_one == 0,
                navigation_queue_frame_message,
                session);
        if (ok) {
            script_runtime_set_images(frame->runtime, &frame->images);
            navigation_bind_frame_images_moved(frame);
        }
        /* Simple dialogs: a same-origin, unsandboxed (or allow-modals)
           chain up to the top-level document shares its page load's
           dialog policy; every other frame's alert/confirm/prompt get the
           default-deny answers without a dialog. */
        if (ok && page_dialog_frame_allowed(
                exposed_same_origin, frame->sandbox_flags,
                script_runtime_dialogs_allowed(frame->parent_runtime)))
            script_runtime_set_dialog_parent(frame->runtime,
                                             frame->parent_runtime);
        /* Microphone: Permissions Policy, from the container's allow
           attribute and the default allowlist 'self'. 'src' (and a bare
           "microphone") is the origin of the src the frame was created
           with, so a frame redirected or navigated elsewhere loses it. */
        if (ok) {
            size_t allow_length = 0;
            const char *allow = frame->element == NULL ? NULL
                : document_attribute(frame->element, "allow", &allow_length);
            char child_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
            if (!tilefinch_url_origin(frame->url, child_origin,
                                      sizeof(child_origin)))
                child_origin[0] = '\0';
            script_runtime_set_media_capture_parent(
                frame->runtime, frame->parent_runtime,
                media_capture_frame_allowed(
                    allow, allow_length, exposed_same_origin,
                    frame->opaque_origin, child_origin, frame->src_origin,
                    script_runtime_media_capture_allowed(
                        frame->parent_runtime)));
        }
    }
    if (ok && frame->runtime != NULL && NAVIGATION_TRACES_FRAME_CAPABILITIES(session)) {
        ok = navigation_install_frame_capability_trace(frame);
    }
    if (ok && frame->runtime != NULL) {
        /* The page's frame answer covers its frames. Without a kept
           response a frame cannot wait for it, so its parser scripts run
           as before. */
        if (session->page.runtime != NULL)
            script_runtime_heavy_frame_begin(
                frame->runtime, session->page.runtime,
                frame->heavy_response != NULL);
        (void) script_runtime_record_navigation_timing(
            frame->runtime, &navigation_timing);
        ExternalScriptMetrics metrics = {0};
        char frame_base_url[NAVIGATION_URL_LIMIT];
        ok = navigation_document_resource_base(
            &frame->document, frame->url, frame_base_url);
        if (ok) {
            ok = document_scripts_execute(
                &frame->document, frame->runtime, session->budget,
                session->browser_session, frame_base_url, frame->url,
                frame->referrer_policy, 16,
                session->maximum_script_bytes > 1024u * 1024u
                    ? session->maximum_script_bytes : 1024u * 1024u,
                navigation_frame_script_file_bytes(session), 15000,
                session->page.resource_scheduler,
                &metrics, &frame->script_result)
                && script_runtime_finish_loading(frame->runtime,
                                                 &frame->script_result);
        }
    }
    size_t held_bytes = 0;
    if (!ok && frame->runtime != NULL && frame->heavy_response != NULL
        && script_runtime_heavy_frame_held(frame->runtime, &held_bytes))
        return navigation_frame_hold_heavy(session, frame, held_bytes);
    return navigation_finish_frame(session, frame, ok, parent_state_oom);
}

/* Commits a document that was in memory, as a response with its text. */
static bool navigation_complete_local_frame(NavigationSession *session,
                                            NavigationFrame *frame)
{
    const ScriptFrameNavigation *request = frame->request;
    FetchResult *fetch = fetch_result_create(session->budget);
    if (fetch == NULL) return false;
    fetch->data = budget_malloc(session->budget, request->body_length + 1u);
    if (fetch->data != NULL) {
        memcpy(fetch->data, request->body, request->body_length);
        fetch->data[request->body_length] = '\0';
        fetch->length = request->body_length;
        fetch->capacity = request->body_length + 1u;
        fetch->status_code = 200;
        snprintf(fetch->content_type, sizeof(fetch->content_type), "%s",
                 request->content_type);
    }
    bool completed = navigation_complete_frame_response(
        session, frame, fetch->data != NULL, fetch, false);
    fetch_result_free(fetch);
    return completed;
}

static bool navigation_complete_frame(NavigationSession *session,
                                      NavigationFrame *frame,
                                      bool fetched_ok, FetchResult *fetch)
{
    return navigation_complete_frame_response(session, frame, fetched_ok,
                                              fetch, false);
}

#if !defined(__PSP__)
NavigationFrame *navigation_test_add_frame(NavigationSession *session)
{
    return navigation_frame_place(session);
}

/* The unit fetch backend has no frame responses: complete a discovered frame
   with a synthetic response, as the runtime pump does when its fetch ends. */
bool navigation_test_complete_frame_with_headers(
    NavigationSession *session, NavigationFrame *frame, long status_code,
    const char *html, size_t length, const char *response_headers)
{
    if (session == NULL || frame == NULL || html == NULL
        || length == SIZE_MAX) return false;
    FetchResult *fetch = fetch_result_create(session->budget);
    if (fetch == NULL) return false;
    fetch->data = budget_malloc(session->budget, length + 1u);
    if (fetch->data == NULL) {
        fetch_result_free(fetch);
        return false;
    }
    memcpy(fetch->data, html, length);
    fetch->data[length] = '\0';
    fetch->length = length;
    fetch->capacity = length + 1u;
    fetch->status_code = status_code;
    snprintf(fetch->content_type, sizeof(fetch->content_type), "text/html");
    if (response_headers != NULL) {
        int written = snprintf(fetch->response_headers,
                               sizeof(fetch->response_headers), "%s",
                               response_headers);
        if (written <= 0) fetch->response_headers_length = 0u;
        else if ((size_t) written >= sizeof(fetch->response_headers))
            fetch->response_headers_length = sizeof(fetch->response_headers) - 1u;
        else fetch->response_headers_length = (size_t) written;
    }
    frame->fetch_pending = true;
    bool completed = navigation_complete_frame(session, frame, true, fetch);
    fetch_result_free(fetch);
    return completed;
}

bool navigation_test_complete_frame(NavigationSession *session,
                                    NavigationFrame *frame, long status_code,
                                    const char *html, size_t length)
{
    return navigation_test_complete_frame_with_headers(
        session, frame, status_code, html, length, NULL);
}
#endif

/* Resume the already-parsed child after its earlier scripts have run. The
   script loader's bounded completed-handle set skips those scripts, while
   the pending one and its successors run with the page's answer. */
static bool navigation_resume_live_heavy_frame(NavigationSession *session,
                                               NavigationFrame *frame)
{
    char base_url[NAVIGATION_URL_LIMIT];
    bool ok = navigation_document_resource_base(
        &frame->document, frame->url, base_url);
    if (ok) {
        ExternalScriptMetrics metrics = {0};
        ok = document_scripts_execute(
            &frame->document, frame->runtime, session->budget,
            session->browser_session, base_url, frame->url,
            frame->referrer_policy, 16,
            session->maximum_script_bytes > 1024u * 1024u
                ? session->maximum_script_bytes : 1024u * 1024u,
            navigation_frame_script_file_bytes(session), 15000,
            session->page.resource_scheduler,
            &metrics, &frame->script_result)
            && script_runtime_finish_loading(frame->runtime,
                                             &frame->script_result);
    }
    return navigation_finish_frame(session, frame, ok, false);
}

/* Once the page has its frame answer (or no longer asks), a frame with no
   earlier scripts reloads from its response. A live child resumes in place. */
static bool navigation_resume_heavy_frames(NavigationSession *session)
{
    if (session->page.runtime == NULL
        || script_runtime_heavy_frames_ask(session->page.runtime))
        return true;
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (!frame->heavy_held || frame->retired) continue;
        frame->heavy_held = false;
        frame->heavy_held_bytes = 0;
        if (frame->runtime != NULL) {
            /* The response is still owned by the frame until the resumed
               pass finishes; its cookies are never taken again. */
            if (!navigation_resume_live_heavy_frame(session, frame))
                return false;
            if (session->page.runtime == NULL) return true;
            continue;
        }
        FetchResult *response = frame->heavy_response;
        frame->heavy_response = NULL;
        if (response == NULL) continue;
        frame->fetch_pending = true;
        bool completed = navigation_complete_frame_response(
            session, frame, true, response, true);
        fetch_result_free(response);
        if (!completed) return false;
        if (session->page.runtime == NULL) return true;
    }
    return true;
}

bool navigation_heavy_state(NavigationSession *session,
                            ScriptHeavyState *state)
{
    if (state != NULL) memset(state, 0, sizeof(*state));
    return session != NULL && state != NULL && session->page.loaded
        && session->page.runtime != NULL
        && script_runtime_heavy_state(session->page.runtime, state);
}

bool navigation_heavy_frames(NavigationSession *session,
                             NavigationHeavyFrames *frames)
{
    if (frames != NULL) memset(frames, 0, sizeof(*frames));
    if (session == NULL || frames == NULL || !session->page.loaded)
        return false;
    const ScriptRuntime *top = session->page.runtime;
    frames->asks = script_runtime_heavy_frames_ask(top);
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (frame->heavy_response != NULL) {
            frames->kept_responses++;
            frames->kept_bytes += frame->heavy_response->length;
        }
        if (frame->retired || top == NULL) continue;
        size_t scripts = 0, bytes = 0, refused = 0;
        if (frame->heavy_held) {
            scripts = 1;
            bytes = frame->heavy_held_bytes;
        } else {
            script_runtime_heavy_frame_counts(frame->runtime, &scripts,
                                              &bytes, &refused);
        }
        if (scripts != 0 && frames->waiting_scripts == 0)
            snprintf(frames->url, sizeof(frames->url), "%s", frame->url);
        frames->waiting_scripts = scripts > SIZE_MAX - frames->waiting_scripts
            ? SIZE_MAX : frames->waiting_scripts + scripts;
        frames->waiting_bytes = bytes > SIZE_MAX - frames->waiting_bytes
            ? SIZE_MAX : frames->waiting_bytes + bytes;
        frames->refused_scripts =
            refused > SIZE_MAX - frames->refused_scripts
            ? SIZE_MAX : frames->refused_scripts + refused;
    }
    return true;
}

bool navigation_answer_heavy(NavigationSession *session, bool run)
{
    return session != NULL && session->page.runtime != NULL
        && script_runtime_answer_heavy(session->page.runtime, run);
}

bool navigation_answer_heavy_frames(NavigationSession *session, bool run)
{
    if (session == NULL || session->page.runtime == NULL) return false;
    script_runtime_answer_heavy_frames(session->page.runtime, run);
    bool waiting = false;
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (frame->retired) continue;
        if (frame->runtime != NULL) {
            bool realm_waiting = script_runtime_answer_heavy(
                frame->runtime, run);
            if (frame->heavy_held || realm_waiting) waiting = true;
        } else if (frame->heavy_held)
            waiting = true;
    }
    return waiting;
}

bool navigation_progress_frames(NavigationSession *session)
{
    if (!navigation_retire_detached_frames(session)) return false;
    /* One document from memory a turn: each can cost a realm, and the page
       goes on between them. */
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (!frame->fetch_pending || !frame->local) continue;
        if (!navigation_complete_local_frame(session, frame)) return false;
        if (session->page.runtime == NULL) return true;
        break;
    }
    if (session->page.resource_scheduler == NULL) return true;
    if (!navigation_resume_heavy_frames(session)) return false;
    (void) fetch_scheduler_pump(session->page.resource_scheduler,
                                NAVIGATION_PAGE_FETCH_SLOT_LIMIT, 4);
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        if (!frame->fetch_pending || frame->local) continue;
        bool fetched_ok = false;
        FetchResult *fetch = fetch_result_create(session->budget);
        if (fetch == NULL) return false;
        if (!fetch_scheduler_take(session->page.resource_scheduler,
                                  frame->fetch_request_id,
                                  &fetched_ok, fetch)) {
            fetch_result_free(fetch);
            continue;
        }
        if (!navigation_complete_frame(session, frame, fetched_ok, fetch)) {
            fetch_result_free(fetch);
            return false;
        }
        fetch_result_free(fetch);
        /* Completion retired a page realm that ran out of heap, with every
           frame that had not loaded and every queued message. */
        if (session->page.runtime == NULL) return true;
    }
    return navigation_deliver_frame_messages(session);
}

bool navigation_collect_frame_capability_trace(NavigationSession *session)
{
    if (session == NULL || !NAVIGATION_TRACES_FRAME_CAPABILITIES(session)) return true;
    static const char report[] =
        "{globalThis.__tilefinchFrameSummaryBeforeTrace=globalThis.pocSummary;"
        "const trace=globalThis.__tilefinchCapabilityTrace,"
        "missing=trace?[...trace.missing].filter(name=>"
        "!/^element[.][a-z0-9-]+[.]__(handle|shadow)/.test(name)).sort():[],"
        "seen=trace?[...trace.seen.entries()].sort((a,b)=>"
        "b[1]-a[1]||a[0].localeCompare(b[0])).slice(0,64):[];"
        "globalThis.pocSummary='missing='+missing.join(',')+'|seen='+"
        "seen.map(item=>item[0]+'*'+item[1]).join(',')+'|evals='+"
        "(Array.isArray(globalThis.__tilefinchEvalSources)?"
        "globalThis.__tilefinchEvalSources.map(source=>source.length).join(','):"
        "'unavailable');}";
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = session->page.frames[i];
        char function_name[64] = {0};
        if (frame->runtime != NULL
            && navigation_stack_function_name(frame->script_result.last_reject_stack,
                                   function_name,
                                    sizeof(function_name))) {
            char select_function[320];
            snprintf(select_function, sizeof(select_function),
                     "try{globalThis.__tilefinchRejectFunction="
                     "__tilefinchDiagnosticLookup('%s')}catch(error){"
                     "globalThis.__tilefinchRejectLookupError=String(error)}",
                     function_name);
            if (!script_runtime_evaluate_diagnostic(
                    frame->runtime, select_function,
                    "<frame-reject-function>", &frame->script_result)) {
                return false;
            }
        }
        if (frame->runtime != NULL) {
            if (!script_runtime_evaluate_diagnostic(
                    frame->runtime, report, "<frame-capability-report>",
                    &frame->script_result)) return false;
            snprintf(frame->capability_trace,
                     sizeof(frame->capability_trace), "%s",
                     frame->script_result.summary);
            snprintf(session->last_frame_trace,
                     sizeof(session->last_frame_trace), "%s",
                     frame->capability_trace);
            snprintf(session->last_frame_trace_url,
                     sizeof(session->last_frame_trace_url), "%s",
                     frame->url);
            static const char restore[] =
                "globalThis.pocSummary="
                "globalThis.__tilefinchFrameSummaryBeforeTrace;";
            (void) script_runtime_evaluate_diagnostic(
                frame->runtime, restore, "<frame-capability-restore>",
                &frame->script_result);
        }
        navigation_collect_stack_source_context(frame,
            frame->script_result.last_reject_stack);
    }
    return true;
}

#include "navigation/events.inc"
