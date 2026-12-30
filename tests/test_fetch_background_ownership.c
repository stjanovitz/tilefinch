#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../src/fetch/background_request_slot.h"
#include "../src/psp_media_hls_policy.h"

typedef enum {
    MODEL_FREE = 0,
    MODEL_QUEUED,
    MODEL_RUNNING,
    MODEL_COMPLETE
} ModelState;

typedef struct {
    ModelState state;
    uint32_t generation;
    bool cancel_requested;
    uint32_t route_generation;
    uint8_t owner;
} ModelSlot;

typedef enum {
    MODEL_OWNER_NONE = 0,
    MODEL_OWNER_DOCUMENT,
    MODEL_OWNER_THUMBNAIL,
    MODEL_OWNER_MEDIA_RANGE
} ModelOwner;

static int failures;
#define CHECK(value) do { if (!(value)) { \
    fprintf(stderr, "background-ownership failed at %s:%d: %s\n", \
            __FILE__, __LINE__, #value); failures++; \
} } while (0)

static void test_terminal_tls_metadata(void)
{
    FetchBackgroundResult result = {0};
    fetch_background_terminal_tls_metadata(&result, 60, false, 0, true);
    CHECK(result.transport_code == 60 && result.tls_verification_failed
          && !result.tls_verify_result_available);
    fetch_background_terminal_tls_metadata(&result, 60, true, 512, true);
    CHECK(result.tls_verify_result_available && result.tls_verify_result == 512
          && result.tls_verification_failed);
    /* A drained streaming tail retains the captured error and certificate
       facts instead of manufacturing a successful terminal code. */
    fetch_background_terminal_tls_metadata(&result, result.transport_code,
        result.tls_verify_result_available, result.tls_verify_result, true);
    CHECK(result.transport_code == 60 && result.tls_verify_result == 512);
    fetch_background_terminal_tls_metadata(&result, 56, true, 0, false);
    CHECK(result.transport_code == 56 && !result.tls_verification_failed);
    fetch_background_terminal_tls_metadata(&result, 0, true, 0, false);
    CHECK(result.transport_code == 0 && result.tls_verify_result_available
          && !result.tls_verification_failed);
}

static void test_fixed_slab_admission_and_refusal(void)
{
    Budget budget;
    budget_init(&budget, 1024u * 1024u);
    unsigned char *buffers[FETCH_BACKGROUND_ACTIVE_LIMIT] = {NULL};
    size_t added = 99u;

    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 1u, &added)
          == FETCH_BACKGROUND_ENQUEUE_ADMITTED);
    CHECK(added == 1u && buffers[0] != NULL && buffers[1] == NULL);
    size_t first_charge = budget.current;
    unsigned char *first = buffers[0];

    budget_inject_failure_after(&budget, 0u);
    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 2u, &added)
          == FETCH_BACKGROUND_ENQUEUE_MEMORY);
    CHECK(added == 0u && buffers[0] == first && buffers[1] == NULL);
    CHECK(budget.current == first_charge);
    budget_clear_failure_injection(&budget);

    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 2u, &added)
          == FETCH_BACKGROUND_ENQUEUE_ADMITTED);
    CHECK(added == 1u && buffers[0] == first && buffers[1] != NULL);
    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 2u, &added)
          == FETCH_BACKGROUND_ENQUEUE_ADMITTED && added == 0u);
    budget_free(&budget, buffers[1]);
    budget_free(&budget, buffers[0]);
    CHECK(budget.current == 0u);

    buffers[0] = NULL;
    buffers[1] = NULL;
    budget_inject_failure_after(&budget, 1u);
    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 2u, &added)
          == FETCH_BACKGROUND_ENQUEUE_MEMORY);
    CHECK(added == 0u && buffers[0] == NULL && buffers[1] == NULL);
    CHECK(budget.current == 0u);
    budget_clear_failure_injection(&budget);
    CHECK(fetch_background_fixed_buffers_ensure(
              &budget, buffers, 3u, &added)
          == FETCH_BACKGROUND_ENQUEUE_SATURATED);
    CHECK(budget.current == 0u);
}

static void test_redirect_cookie_overflow_policy(void)
{
    CHECK(fetch_background_redirect_cookie_overflow_fatal(
        false, 302, true));
    CHECK(!fetch_background_redirect_cookie_overflow_fatal(
        true, 302, true));
    CHECK(!fetch_background_redirect_cookie_overflow_fatal(
        false, 302, false));
    CHECK(!fetch_background_redirect_cookie_overflow_fatal(
        false, 304, true));
    CHECK(!fetch_background_redirect_cookie_overflow_fatal(
        false, 200, true));

    /* A redirect's body is left out whoever follows it, and a long one
       ends the hop instead of failing it. */
    CHECK(fetch_background_redirect_body_unread(302, true));
    CHECK(fetch_background_redirect_body_unread(308, true));
    CHECK(!fetch_background_redirect_body_unread(302, false));
    CHECK(!fetch_background_redirect_body_unread(300, true));
    CHECK(!fetch_background_redirect_body_unread(200, true));
    CHECK(!fetch_background_redirect_drain_ended(64u * 1024u));
    CHECK(fetch_background_redirect_drain_ended(64u * 1024u + 1u));

    /* A followed redirect's Location must arrive whole in the buffer the
       worker keeps it in, whatever the header snapshot held. */
    CHECK(!fetch_background_redirect_location_lost(302, 20u, 64u));
    CHECK(!fetch_background_redirect_location_lost(308, 63u, 64u));
    CHECK(fetch_background_redirect_location_lost(301, 64u, 64u));
    CHECK(fetch_background_redirect_location_lost(303, 99u, 64u));
    CHECK(fetch_background_redirect_location_lost(307, 8192u, 8192u));
    CHECK(!fetch_background_redirect_location_lost(307, 8191u, 8192u));
    /* Statuses nothing follows: their Location is never a target. */
    CHECK(!fetch_background_redirect_location_lost(300, 99u, 64u));
    CHECK(!fetch_background_redirect_location_lost(304, 99u, 64u));
    CHECK(!fetch_background_redirect_location_lost(305, 99u, 64u));
    CHECK(!fetch_background_redirect_location_lost(200, 99u, 64u));

    CHECK(fetch_background_cookie_capture_policy(20u, 0u, 0u)
          == FETCH_BACKGROUND_COOKIE_CAPTURED);
    CHECK(fetch_background_cookie_capture_policy(
              FETCH_SET_COOKIE_LIMIT, 0u, 0u)
          == FETCH_BACKGROUND_COOKIE_REJECTED);
    CHECK(fetch_background_cookie_capture_policy(
              20u, FETCH_RESPONSE_COOKIE_CAPACITY, 0u)
          == FETCH_BACKGROUND_COOKIE_TRUNCATED);
    CHECK(fetch_background_cookie_capture_policy(
              4095u, 4u,
              FETCH_BACKGROUND_RESPONSE_COOKIE_BYTES - 4095u)
          == FETCH_BACKGROUND_COOKIE_TRUNCATED);

    CHECK(fetch_background_header_line_ignored(true, false, false));
    CHECK(fetch_background_header_line_ignored(true, true, false));
    CHECK(fetch_background_header_line_ignored(true, true, true));
    CHECK(!fetch_background_header_line_ignored(false, true, false));
    CHECK(!fetch_background_header_line_ignored(true, false, true));
    CHECK(!fetch_background_header_block_publishable(false, 302, true));
    CHECK(fetch_background_header_block_publishable(true, 302, true));
    CHECK(fetch_background_header_block_publishable(false, 200, false));

    CHECK(fetch_background_stream_publication_target(
              16u * 1024u, 256u * 1024u) == 16u * 1024u);
    CHECK(fetch_background_stream_publication_target(
              49u * 1024u, 256u * 1024u)
          == FETCH_BACKGROUND_STREAM_PUBLICATION_MAX);
    CHECK(fetch_background_stream_publication_target(
              SIZE_MAX, 32u * 1024u) == 32u * 1024u);
    CHECK(PSP_HLS_PLAYLIST_CHUNK_BYTES
          == FETCH_BACKGROUND_STREAM_PUBLICATION_MAX);
    CHECK(psp_hls_playlist_retry_allowed(0u, true));
    CHECK(psp_hls_playlist_retry_allowed(1u, true));
    CHECK(!psp_hls_playlist_retry_allowed(2u, true));
    CHECK(!psp_hls_playlist_retry_allowed(0u, false));
}

static uint64_t model_claim(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT],
    FetchBackgroundLane lane, bool priority_active)
{
    unsigned limit = fetch_background_admission_slot_limit(
        lane, priority_active);
    for (unsigned at = 0; at < limit; at++) {
        if (slots[at].state != MODEL_FREE) continue;
        slots[at].generation = fetch_background_generation_next(
            slots[at].generation);
        slots[at].cancel_requested = false;
        slots[at].state = MODEL_QUEUED;
        return fetch_background_request_id_make(
            at, slots[at].generation);
    }
    return 0;
}

static uint64_t model_claim_owned(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT], FetchBackgroundLane lane,
    bool priority_active, ModelOwner owner, uint32_t route_generation)
{
    uint64_t id = model_claim(slots, lane, priority_active);
    if (id == 0) return 0;
    unsigned at = fetch_background_request_id_slot(id);
    slots[at].owner = (uint8_t) owner;
    slots[at].route_generation = route_generation;
    return id;
}

static bool model_matches(const ModelSlot *slot, uint64_t id)
{
    return slot != NULL && slot->generation
        == fetch_background_request_id_generation(id);
}

static void model_cancel(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT], uint64_t id)
{
    unsigned at = fetch_background_request_id_slot(id);
    if (at >= FETCH_BACKGROUND_REQUEST_LIMIT
        || !model_matches(&slots[at], id)) return;
    slots[at].cancel_requested = true;
    if (slots[at].state == MODEL_QUEUED
        || slots[at].state == MODEL_COMPLETE) {
        slots[at].state = MODEL_FREE;
    }
}

static void model_complete(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT], uint64_t id)
{
    unsigned at = fetch_background_request_id_slot(id);
    /* A completion from an older generation is discarded. It must never
       publish into a descriptor which has since been reused. */
    if (at >= FETCH_BACKGROUND_REQUEST_LIMIT
        || !model_matches(&slots[at], id)
        || slots[at].state != MODEL_RUNNING) return;
    slots[at].state = slots[at].cancel_requested
        ? MODEL_FREE : MODEL_COMPLETE;
}

static void model_cancel_all(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT])
{
    for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
        if (slots[at].state == MODEL_FREE) continue;
        model_cancel(slots, fetch_background_request_id_make(
            at, slots[at].generation));
    }
}

static size_t model_retire_cancelled(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT])
{
    size_t retired = 0;
    for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
        if (slots[at].state != MODEL_RUNNING
            || !slots[at].cancel_requested) continue;
        slots[at].state = MODEL_FREE;
        retired++;
    }
    return retired;
}

static uint64_t model_claim_eventually(
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT], FetchBackgroundLane lane,
    bool priority_active, ModelOwner owner, uint32_t route_generation)
{
    for (unsigned acknowledgement = 0;
         acknowledgement <= FETCH_BACKGROUND_REQUEST_LIMIT;
         acknowledgement++) {
        uint64_t id = model_claim_owned(
            slots, lane, priority_active, owner, route_generation);
        if (id != 0) return id;
        for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
            if (slots[at].state != MODEL_RUNNING
                || !slots[at].cancel_requested) continue;
            (void) model_retire_cancelled(slots);
            break;
        }
    }
    return 0;
}

static void test_running_cancellation_releases_admission_on_worker_turn(void)
{
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    uint64_t ids[FETCH_BACKGROUND_REQUEST_LIMIT] = {0};
    for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
        ids[at] = model_claim(slots, FETCH_BACKGROUND_LANE_BLOCKING, false);
        CHECK(ids[at] != 0);
        slots[at].state = MODEL_RUNNING;
    }
    model_cancel_all(slots);
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_BLOCKING, false) == 0);
    CHECK(model_retire_cancelled(slots) == FETCH_BACKGROUND_REQUEST_LIMIT);
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, false) != 0);
}

static uint32_t random_next(uint32_t *state)
{
    *state = *state * UINT32_C(1664525) + UINT32_C(1013904223);
    return *state;
}

static void test_reserved_eventual_admission(void)
{
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    uint64_t normal[FETCH_BACKGROUND_REQUEST_LIMIT] = {0};
    unsigned normal_limit = FETCH_BACKGROUND_REQUEST_LIMIT
        - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS
        - FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS;
    for (unsigned at = 0; at < normal_limit; at++) {
        normal[at] = model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, true);
        CHECK(normal[at] != 0);
    }
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, true) == 0);
    uint64_t foreground_a = model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true);
    uint64_t foreground_b = model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true);
    CHECK(foreground_a != 0 && foreground_b != 0);
    CHECK(fetch_background_request_id_slot(foreground_a) >= normal_limit);
    CHECK(fetch_background_request_id_slot(foreground_b) >= normal_limit);
    for (unsigned at = 0; at < normal_limit; at++) model_cancel(slots, normal[at]);
    model_cancel(slots, foreground_a);
    model_cancel(slots, foreground_b);
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true) != 0);
}

static void test_priority_release_restores_page_capacity(void)
{
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    unsigned reduced_limit = FETCH_BACKGROUND_REQUEST_LIMIT
        - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS
        - FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS;
    unsigned page_limit = FETCH_BACKGROUND_REQUEST_LIMIT
        - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS;

    /* Repeated player open/close cycles must not progressively reduce the
       page lane. `priority_active=false` models the session releasing its
       media reservation as soon as the player becomes hidden. */
    for (unsigned cycle = 0; cycle < 4096u; cycle++) {
        uint64_t requests[FETCH_BACKGROUND_REQUEST_LIMIT] = {0};
        for (unsigned at = 0; at < reduced_limit; at++) {
            requests[at] = model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, true);
            CHECK(requests[at] != 0);
        }
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, true) == 0);

        for (unsigned at = 0; at < reduced_limit; at++)
            model_cancel(slots, requests[at]);

        for (unsigned at = 0; at < page_limit; at++) {
            requests[at] = model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, false);
            CHECK(requests[at] != 0);
        }
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY, false) == 0);
        for (unsigned at = 0; at < page_limit; at++)
            model_cancel(slots, requests[at]);
    }
}

static void test_generation_wrap_and_late_completion(void)
{
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    slots[0].generation = UINT32_MAX;
    uint64_t first = model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true);
    CHECK(fetch_background_request_id_generation(first) == 1u);
    slots[0].state = MODEL_RUNNING;
    model_cancel(slots, first);
    model_complete(slots, first);
    CHECK(slots[0].state == MODEL_FREE);
    uint64_t replacement = model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true);
    CHECK(replacement != 0 && replacement != first);
    slots[0].state = MODEL_RUNNING;
    model_complete(slots, first);
    CHECK(slots[0].state == MODEL_RUNNING
          && slots[0].generation
                 == fetch_background_request_id_generation(replacement));
}

static void test_randomized_interleavings(void)
{
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    uint64_t history[128] = {0};
    size_t history_at = 0;
    uint32_t random = UINT32_C(0x51a7c0de);
    for (unsigned step = 0; step < 200000u; step++) {
        uint32_t choice = random_next(&random);
        unsigned slot = (choice >> 8) % FETCH_BACKGROUND_REQUEST_LIMIT;
        switch (choice % 7u) {
        case 0:
        case 1: {
            FetchBackgroundLane lane = (FetchBackgroundLane)
                ((choice >> 16) % 3u);
            bool priority = (choice & 0x40000u) != 0;
            uint64_t id = model_claim(slots, lane, priority);
            if (id != 0) {
                history[history_at++ % 128u] = id;
                unsigned page_limit = FETCH_BACKGROUND_REQUEST_LIMIT
                    - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS;
                if (lane != FETCH_BACKGROUND_LANE_BLOCKING) {
                    CHECK(fetch_background_request_id_slot(id) < page_limit);
                }
                if (priority && lane == FETCH_BACKGROUND_LANE_ORDINARY) {
                    CHECK(fetch_background_request_id_slot(id)
                          < page_limit - FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS);
                }
            }
            break;
        }
        case 2:
            if (slots[slot].state == MODEL_QUEUED)
                slots[slot].state = MODEL_RUNNING;
            break;
        case 3:
            if (slots[slot].state == MODEL_RUNNING) {
                model_complete(slots, fetch_background_request_id_make(
                    slot, slots[slot].generation));
            }
            break;
        case 4:
            model_cancel(slots, history[(choice >> 16) % 128u]);
            break;
        case 5:
            /* Deliberately deliver a potentially stale completion. */
            model_complete(slots, history[(choice >> 16) % 128u]);
            break;
        default:
            if (slots[slot].state == MODEL_COMPLETE)
                slots[slot].state = MODEL_FREE;
            break;
        }
        for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
            CHECK(slots[at].generation != 0 || slots[at].state == MODEL_FREE);
            for (unsigned other = at + 1u;
                 other < FETCH_BACKGROUND_REQUEST_LIMIT; other++) {
                if (slots[at].state == MODEL_FREE
                    || slots[other].state == MODEL_FREE) continue;
                CHECK(fetch_background_request_id_make(
                          at, slots[at].generation)
                      != fetch_background_request_id_make(
                          other, slots[other].generation));
            }
        }
    }

    /* Cancellation followed by bounded worker acknowledgement always returns
       every descriptor to the free pool and restores foreground admission. */
    for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
        uint64_t id = fetch_background_request_id_make(
            at, slots[at].generation);
        model_cancel(slots, id);
        if (slots[at].state == MODEL_RUNNING) model_complete(slots, id);
        if (slots[at].state == MODEL_COMPLETE) slots[at].state = MODEL_FREE;
        CHECK(slots[at].state == MODEL_FREE);
    }
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, true) != 0);
}

static void test_randomized_route_churn(void)
{
    enum { ROUTE_HISTORY = 256, ROUTE_STEPS = 100000 };
    ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
    uint64_t history[ROUTE_HISTORY] = {0};
    size_t history_at = 0;
    uint32_t random = UINT32_C(0x7a11f17e);
    uint32_t route_generation = 1;
    bool media_priority = false;

    for (unsigned step = 0; step < ROUTE_STEPS; step++) {
        uint32_t choice = random_next(&random);
        unsigned action = choice % 10u;
        if (action <= 3u) {
            /* Search/results, video, Back, and Home all establish a new
               authoritative route. The incumbent's optional thumbnails and
               the player's ranges are cancelled together; running work may
               acknowledge late, but its generation can no longer publish. */
            model_cancel_all(slots);
            route_generation = fetch_background_generation_next(
                route_generation);
            media_priority = action == 1u;

            /* The single worker can retire at most one cancelled running
               descriptor at a time. Bounded acknowledgements must always
               restore foreground admission; queued descriptors were already
               released synchronously by cancel_all. */
            uint64_t document = model_claim_eventually(
                slots, FETCH_BACKGROUND_LANE_MEDIA, media_priority, MODEL_OWNER_DOCUMENT,
                route_generation);
            CHECK(document != 0);
            if (document != 0) {
                history[history_at++ % ROUTE_HISTORY] = document;
            }

            if (media_priority) {
                /* The two reserved descriptors keep video ranges admissible
                   even when result thumbnails consumed the normal lane just
                   before the route change. */
                for (unsigned range = 0;
                     range < FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS; range++) {
                    uint64_t id = model_claim_eventually(
                        slots, FETCH_BACKGROUND_LANE_MEDIA, true, MODEL_OWNER_MEDIA_RANGE,
                        route_generation);
                    CHECK(id != 0);
                    if (id != 0) history[history_at++ % ROUTE_HISTORY] = id;
                }
            } else if (action == 0u) {
                unsigned normal_limit = FETCH_BACKGROUND_REQUEST_LIMIT
                    - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS
                    - FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS;
                for (unsigned thumbnail = 0;
                     thumbnail < normal_limit; thumbnail++) {
                    uint64_t id = model_claim_owned(
                        slots, FETCH_BACKGROUND_LANE_ORDINARY, false, MODEL_OWNER_THUMBNAIL,
                        route_generation);
                    if (id == 0) break;
                    history[history_at++ % ROUTE_HISTORY] = id;
                }
            }
        } else if (action == 4u) {
            unsigned at = (choice >> 8) % FETCH_BACKGROUND_REQUEST_LIMIT;
            if (slots[at].state == MODEL_QUEUED) {
                slots[at].state = MODEL_RUNNING;
            }
        } else if (action == 5u) {
            unsigned at = (choice >> 8) % FETCH_BACKGROUND_REQUEST_LIMIT;
            if (slots[at].state == MODEL_RUNNING) {
                model_complete(slots, fetch_background_request_id_make(
                    at, slots[at].generation));
            }
        } else if (action == 6u) {
            model_complete(slots,
                history[(choice >> 16) % ROUTE_HISTORY]);
        } else if (action == 7u) {
            model_cancel(slots,
                history[(choice >> 16) % ROUTE_HISTORY]);
        } else {
            unsigned at = (choice >> 8) % FETCH_BACKGROUND_REQUEST_LIMIT;
            if (slots[at].state == MODEL_COMPLETE) {
                slots[at].state = MODEL_FREE;
            }
        }

        for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
            ModelSlot *slot = &slots[at];
            if (slot->state == MODEL_FREE) continue;
            CHECK(slot->generation != 0);
            if (slot->route_generation != route_generation) {
                /* Old-route work may exist only while a running request
                   acknowledges cancellation. It can never become a visible
                   completion belonging to the new page/player. */
                CHECK(slot->state == MODEL_RUNNING);
                CHECK(slot->cancel_requested);
            }
            if (slot->owner == MODEL_OWNER_MEDIA_RANGE) {
                CHECK(media_priority
                      || slot->cancel_requested
                      || slot->route_generation != route_generation);
            }
        }
    }

    model_cancel_all(slots);
    for (unsigned at = 0; at < FETCH_BACKGROUND_REQUEST_LIMIT; at++) {
        if (slots[at].state == MODEL_RUNNING) {
            model_complete(slots, fetch_background_request_id_make(
                at, slots[at].generation));
        }
        if (slots[at].state == MODEL_COMPLETE) slots[at].state = MODEL_FREE;
        CHECK(slots[at].state == MODEL_FREE);
    }
    CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA, false) != 0);
}

/* NW-04 question 1: page and media requests holding every descriptor they
   may take leave one for a blocking request (sync XHR, module import),
   whose thread pumps nothing else while it waits. */
static void test_blocking_lane_reserve(void)
{
    for (unsigned priority = 0; priority < 2u; priority++) {
        ModelSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT] = {{0}};
        unsigned page_limit = FETCH_BACKGROUND_REQUEST_LIMIT
            - FETCH_BACKGROUND_BLOCKING_RESERVED_SLOTS;
        unsigned ordinary_limit = priority != 0u
            ? page_limit - FETCH_BACKGROUND_MEDIA_RESERVED_SLOTS
            : page_limit;
        CHECK(page_limit == 5u);
        for (unsigned at = 0; at < ordinary_limit; at++) {
            CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY,
                              priority != 0u) != 0);
        }
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY,
                          priority != 0u) == 0);
        for (unsigned at = ordinary_limit; at < page_limit; at++) {
            CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA,
                              priority != 0u) != 0);
        }
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_MEDIA,
                          priority != 0u) == 0);
        uint64_t blocking = model_claim(
            slots, FETCH_BACKGROUND_LANE_BLOCKING, priority != 0u);
        CHECK(blocking != 0);
        CHECK(fetch_background_request_id_slot(blocking) == page_limit);
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_BLOCKING,
                          priority != 0u) == 0);
        model_cancel(slots, blocking);
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_ORDINARY,
                          priority != 0u) == 0);
        CHECK(model_claim(slots, FETCH_BACKGROUND_LANE_BLOCKING,
                          priority != 0u) != 0);
    }
}

/* NW-04 question 3: a worker that failed to start is retried by a later
   request, at most once a second. */
static void test_worker_start_retry_spacing(void)
{
    CHECK(fetch_background_start_retry_due(5u, 0u));
    CHECK(!fetch_background_start_retry_due(1000000u, 1000000u));
    CHECK(!fetch_background_start_retry_due(
        1000000u + FETCH_BACKGROUND_START_RETRY_US - 1u, 1000000u));
    CHECK(fetch_background_start_retry_due(
        1000000u + FETCH_BACKGROUND_START_RETRY_US, 1000000u));
    /* A clock that went backwards does not block retries forever. */
    CHECK(fetch_background_start_retry_due(10u, 1000000u));
}

static void test_stream_consumer_deadline(void)
{
    uint64_t pause = 100, deadline = 1000, progress = 100;
    /* Publication, a long consumer turn, then drain without a second curl
       callback: no CURL_WRITEFUNC_PAUSE occurred, but this is backpressure. */
    CHECK(!fetch_background_deadline_eligible(false, false, pause));
    fetch_background_end_consumer_pause(10100, &pause, &deadline, &progress);
    CHECK(pause == 0 && deadline == 11000 && progress == 10100);
    CHECK(fetch_background_deadline_eligible(false, false, pause));
    fetch_background_end_consumer_pause(10200, &pause, &deadline, &progress);
    CHECK(deadline == 11000 && progress == 10100);
    CHECK(!fetch_background_deadline_eligible(true, false, 0));
    CHECK(!fetch_background_deadline_eligible(false, true, 0));
    pause = 10;
    deadline = UINT64_MAX - 5;
    fetch_background_end_consumer_pause(20, &pause, &deadline, &progress);
    CHECK(deadline == UINT64_MAX && pause == 0);
}

/* NW-11: worker hops time a transfer as the browser-thread scheduler path
   does (scheduled_stall_seconds), and a slow stream's bytes do not wait in
   the worker for its 48 KiB publication target. Times in microseconds. */
static void test_worker_timing_rules(void)
{
    const long stall_default = 6;
    const uint64_t deadline = UINT64_C(30000000);
    /* A stream past its headers outlives the request deadline while bytes
       arrive, and ends only after its stall allowance without one. */
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_STREAM, true, 30,
              stall_default, UINT64_C(40000000), deadline,
              UINT64_C(39000000)) == FETCH_BACKGROUND_EXPIRY_NONE);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_STREAM, true, 30,
              stall_default, UINT64_C(46000000), deadline,
              UINT64_C(39000000)) == FETCH_BACKGROUND_EXPIRY_NONE);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_STREAM, true, 30,
              stall_default, UINT64_C(69000000), deadline,
              UINT64_C(39000000)) == FETCH_BACKGROUND_EXPIRY_STALL);
    /* Before its headers the deadline still bounds it. */
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_STREAM, false, 30,
              stall_default, deadline, deadline, UINT64_C(29000000))
          == FETCH_BACKGROUND_EXPIRY_DEADLINE);
    /* A buffered hop whose body starts 8 s after its headers is not
       stalled: the browser-thread path gives it no stall abort. */
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_BUFFERED, true, 0,
              stall_default, UINT64_C(9000000), deadline,
              UINT64_C(1000000)) == FETCH_BACKGROUND_EXPIRY_NONE);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_BUFFERED, true, 0,
              stall_default, deadline, deadline, UINT64_C(29000000))
          == FETCH_BACKGROUND_EXPIRY_DEADLINE);
    /* A caller's stall_abort_seconds holds from the start. */
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_BUFFERED, false, 2,
              stall_default, UINT64_C(3000000), deadline,
              UINT64_C(1000000)) == FETCH_BACKGROUND_EXPIRY_STALL);
    /* Other worker users keep the default rule. */
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_DEFAULT, true, 0,
              stall_default, UINT64_C(7000000), deadline,
              UINT64_C(1000000)) == FETCH_BACKGROUND_EXPIRY_STALL);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_DEFAULT, false, 0,
              stall_default, UINT64_C(7000000), deadline,
              UINT64_C(1000000)) == FETCH_BACKGROUND_EXPIRY_NONE);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_DEFAULT, true, 0,
              stall_default, deadline, deadline, UINT64_C(29999999))
          == FETCH_BACKGROUND_EXPIRY_DEADLINE);
    CHECK(fetch_background_expiry(FETCH_WORKER_TIMING_STREAM, true, 30,
              stall_default, 10, deadline, 20)
          == FETCH_BACKGROUND_EXPIRY_NONE);
    /* 100 bytes of a stream are published 50 ms after the last byte, not
       when 48 KiB have gathered or the transfer ends. */
    CHECK(!fetch_background_stream_idle_publish_due(100, true, false,
              UINT64_C(1049999), UINT64_C(1000000)));
    CHECK(fetch_background_stream_idle_publish_due(100, true, false,
              UINT64_C(1050000), UINT64_C(1000000)));
    CHECK(!fetch_background_stream_idle_publish_due(0, true, false,
              UINT64_C(2000000), UINT64_C(1000000)));
    CHECK(!fetch_background_stream_idle_publish_due(100, false, false,
              UINT64_C(2000000), UINT64_C(1000000)));
    CHECK(!fetch_background_stream_idle_publish_due(100, true, true,
              UINT64_C(2000000), UINT64_C(1000000)));
    CHECK(!fetch_background_stream_idle_publish_due(100, true, false,
              10, 20));
}

static void test_reused_request_slot(void)
{
    static FetchBackgroundSlot slots[FETCH_BACKGROUND_REQUEST_LIMIT];
    FetchBackgroundEnqueueStatus status;
    FetchRequest request = {.force_fresh_connection = true,
        .block_private_network = true, .connect_timeout_ms = 25,
        .worker_timing = FETCH_WORKER_TIMING_STREAM};
    FetchBackgroundSlot *slot = fetch_background_claim_slot(
        slots, FETCH_BACKGROUND_LANE_MEDIA, false, true, &status);
    CHECK(slot == slots && slot->streaming);
    if (slot != slots) return;
    strcpy(slot->if_none_match, "tag");
    strcpy(slot->if_modified_since, "date");
    strcpy(slot->client_hint_tokens, "token");
    strcpy(slot->client_hint_origin, "origin");
    unsigned first = fetch_background_publish_slot(
        slot, &request, 4096, 50, true, 2048, 1000);
    CHECK(slot->if_none_match[0] && slot->if_modified_since[0]);
    for (unsigned i = 1; i < FETCH_BACKGROUND_REQUEST_LIMIT - 3u; ++i)
        CHECK(fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_ORDINARY,
                                          true, true, &status) == &slots[i]);
    CHECK(!fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_ORDINARY,
                                       true, true, &status));
    for (unsigned i = 0; i < 2u; ++i)
        CHECK(fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_MEDIA,
                                          true, false, &status));
    CHECK(!fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_MEDIA,
                                       true, false, &status));
    CHECK(fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_BLOCKING,
                                      true, true, &status));
    CHECK(!fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_BLOCKING,
                                      false, false, &status));
    CHECK(status == FETCH_BACKGROUND_ENQUEUE_SATURATED);
    CHECK(first && slot->stream_chunk_target == 2048 && slot->single_hop
          && slot->private_network.required && slot->force_fresh_connection);
    atomic_store(&slot->cancel_requested, 1);
    atomic_store(&slot->headers_state, FETCH_BACKGROUND_HEADERS_READY);
    atomic_store(&slot->chunk_bytes, 20);
    slot->private_network.blocked = true;
    slot->curl_paused = slot->response_headers_complete = true;
    slot->location_present = true;
    /* Worker retirement followed by refusal of the fixed slab. */
    atomic_store(&slot->state, FETCH_BACKGROUND_SLOT_FREE);
    CHECK(fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_MEDIA,
                                      false, false, &status) == slot);
    CHECK(!slot->streaming && atomic_load(&slot->state) == FETCH_BACKGROUND_SLOT_PREPARING);
    CHECK(!fetch_background_abort_claim(slot, &status, FETCH_BACKGROUND_ENQUEUE_MEMORY));
    CHECK(status == FETCH_BACKGROUND_ENQUEUE_MEMORY && atomic_load(&slot->generation) == first);
    CHECK(fetch_background_claim_slot(slots, FETCH_BACKGROUND_LANE_MEDIA,
                                      false, false, &status) == slot);
    unsigned next = fetch_background_publish_slot(
        slot, &request, 1024, 50, false, 0, 2000);
    CHECK(!slot->if_none_match[0] && !slot->if_modified_since[0]
          && !slot->client_hint_origin[0] && !slot->client_hint_tokens[0]);
    CHECK(next != first && atomic_load(&slot->state) == FETCH_BACKGROUND_SLOT_QUEUED
          && !atomic_load(&slot->cancel_requested) && !atomic_load(&slot->chunk_bytes)
          && atomic_load(&slot->headers_state) == FETCH_BACKGROUND_HEADERS_EMPTY
          && !slot->curl_paused && !slot->response_headers_complete
          && !slot->location_present && !slot->single_hop && !slot->streaming
          && slot->force_fresh_connection && slot->private_network.required
          && !slot->private_network.blocked && slot->deadline_us == 52000);
}

int main(void)
{
    test_reused_request_slot();
    test_terminal_tls_metadata();
    CHECK(fetch_background_scheduler_chunk_capacity(1u) == 1u);
    CHECK(fetch_background_scheduler_chunk_capacity(4096u) == 4096u);
    CHECK(fetch_background_scheduler_chunk_capacity(256u * 1024u)
          == FETCH_BACKGROUND_STREAM_BUFFER_BYTES);
    test_fixed_slab_admission_and_refusal();
    CHECK(!fetch_background_setup_yield_due(false, 10000, 0));
    CHECK(fetch_background_setup_yield_due(true, 10000, 0));
    CHECK(!fetch_background_setup_yield_due(true, 13999, 10000));
    CHECK(fetch_background_setup_yield_due(true, 14000, 10000));
    CHECK(!fetch_background_setup_yield_due(true, 9999, 10000));
    CHECK(!fetch_background_setup_yield_due(true, UINT64_MAX, UINT64_MAX - 3999));
    CHECK(fetch_background_setup_yield_due(true, UINT64_MAX, UINT64_MAX - 4000));
    CHECK(fetch_background_progress_after_setup(9, 10, 24) == 23);
    CHECK(fetch_background_progress_after_setup(23, 10, 24) == 24);
    CHECK(fetch_background_progress_after_setup(25, 10, 24) == 25);
    CHECK(fetch_background_progress_after_setup(9, 10, 8) == 9);
    CHECK(fetch_background_progress_after_setup(UINT64_MAX - 8,
        UINT64_MAX - 4, UINT64_MAX) == UINT64_MAX - 4);
    test_stream_consumer_deadline();
    test_worker_start_retry_spacing();
    test_blocking_lane_reserve();
    test_worker_timing_rules();
    test_redirect_cookie_overflow_policy();
    test_reserved_eventual_admission();
    test_running_cancellation_releases_admission_on_worker_turn();
    test_priority_release_restores_page_capacity();
    test_generation_wrap_and_late_completion();
    test_randomized_interleavings();
    test_randomized_route_churn();
    if (failures != 0) return 1;
    puts("fetch background ownership tests passed");
    return 0;
}
