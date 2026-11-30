#include "tilefinch/preview_policy.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) do {                                              \
    if (!(condition)) {                                                    \
        fprintf(stderr, "CHECK failed at %s:%d: %s\n",                    \
                __FILE__, __LINE__, #condition);                           \
        return 1;                                                          \
    }                                                                      \
} while (0)

enum { VIEWPORT = 272, BASE = 408 };

/* The clock new inputs carry. The cases that are not about resting run far
   in the future, with attempts that cost nothing, so no rest applies. */
static uint64_t test_now;

static PreviewPolicyInput input_at(size_t bytes, size_t elements, int reader)
{
    return (PreviewPolicyInput) {
        .now_us = test_now,
        .parsed_bytes = bytes,
        .closed_content_elements = elements,
        .reader_y = reader,
        .viewport_height = VIEWPORT,
        .base_limit_y = BASE
    };
}

/* Runs one attempt through the policy as the stream does and paints it,
   cost microseconds after it started; the input's clock moves on to then. */
static PreviewDecision attempt_costing(
    PreviewPolicy *policy, PreviewPolicyInput *input, uint64_t cost,
    int content_end, bool truncated, bool filled)
{
    preview_policy_observe(policy, input);
    PreviewDecision decision = preview_policy_decide(policy, input);
    if (decision.action == PREVIEW_ACTION_NONE) return decision;
    preview_policy_note_check(policy, &decision);
    preview_policy_attempt_started(policy, &decision, input->parsed_bytes,
                                   input->now_us);
    input->now_us += cost;
    PreviewPaintResult result = {
        .retained = true, .content_end_y = content_end,
        .truncated = truncated, .first_screen_filled = filled
    };
    int previous = input->live ? input->live_content_end_y : 0;
    preview_policy_painted(policy, &decision, &result, previous,
                           input->now_us);
    input->live = true;
    input->live_truncated = truncated;
    input->live_content_end_y = content_end;
    input->live_closed_elements = input->closed_content_elements;
    return decision;
}

static PreviewDecision attempt(PreviewPolicy *policy, PreviewPolicyInput *input,
                               int content_end, bool truncated, bool filled)
{
    return attempt_costing(policy, input, 0, content_end, truncated, filled);
}

static bool is_none(PreviewDecision decision, const char *reason)
{
    return decision.action == PREVIEW_ACTION_NONE && decision.reason != NULL
        && strcmp(decision.reason, reason) == 0
        && decision.resting == (strcmp(reason, "resting") == 0);
}

/* After any attempt, no extension starts until the stream has had
   PREVIEW_POLICY_EXTENSION_REST times its cost: each one lays the document
   out from the top while the parser waits. */
static int test_rest(void)
{
    enum { COST = 50000 };
    const uint64_t rest = PREVIEW_POLICY_EXTENSION_REST * (uint64_t) COST;
    PreviewPolicy policy;
    PreviewDecision d;

    /* 1. A truncated preview (it doubles without new bytes): the extension
       after one that cost COST waits REST * COST from its end, then has
       today's limit. */
    preview_policy_init(&policy);
    test_now = 1000000;
    PreviewPolicyInput in = input_at(10000, 60, 0);
    CHECK(attempt(&policy, &in, 408, true, true).action
          == PREVIEW_ACTION_FIRST);
    in.reader_y = 200;
    CHECK(attempt_costing(&policy, &in, COST, 1200, true, true).action
          == PREVIEW_ACTION_EXTEND);
    uint64_t painted_at = in.now_us;
    in.reader_y = 1000;
    in.now_us = painted_at + rest - 1;
    CHECK(is_none(preview_policy_decide(&policy, &in), "resting"));
    in.now_us = painted_at + rest;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND && !d.resting
          && d.limit_y == 2 * 1200 && d.fresh);

    /* 2. A covered preview that already has the bytes and elements for the
       next one rests the same way. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    in.now_us = 1000000;
    (void) attempt(&policy, &in, 400, false, true);
    in.reader_y = 300;
    in.closed_content_elements += PREVIEW_POLICY_EXTENSION_ELEMENTS;
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    CHECK(attempt_costing(&policy, &in, COST, 900, false, true).action
          == PREVIEW_ACTION_EXTEND);
    painted_at = in.now_us;
    in.reader_y = 700;
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    in.closed_content_elements += PREVIEW_POLICY_EXTENSION_ELEMENTS;
    in.now_us = painted_at + rest - 1;
    CHECK(is_none(preview_policy_decide(&policy, &in), "resting"));
    in.now_us = painted_at + rest;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND && d.limit_y == 2 * 900);

    /* 3. "ahead" and "no-content" keep their meaning while resting. */
    in.now_us = painted_at + rest - 1;
    in.reader_y = 50;
    CHECK(is_none(preview_policy_decide(&policy, &in), "ahead"));
    in.reader_y = 700;
    in.parsed_bytes = policy.attempt_bytes + PREVIEW_POLICY_EXTENSION_BYTES - 1;
    CHECK(is_none(preview_policy_decide(&policy, &in), "no-content"));

    /* 4. A failed and an empty extension start a rest too. */
    for (int empty = 0; empty < 2; empty++) {
        preview_policy_init(&policy);
        in = input_at(10000, 60, 0);
        in.now_us = 1000000;
        (void) attempt(&policy, &in, 1200, true, true);
        in.reader_y = 1000;
        preview_policy_observe(&policy, &in);
        d = preview_policy_decide(&policy, &in);
        CHECK(d.action == PREVIEW_ACTION_EXTEND);
        preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                       in.now_us);
        in.now_us += COST;
        if (empty) {
            preview_policy_empty(&policy, &d, in.closed_content_elements,
                                 true, in.now_us);
        } else {
            preview_policy_failed(&policy, in.now_us);
        }
        uint64_t ended_at = in.now_us;
        in.now_us = ended_at + rest - 1;
        CHECK(is_none(preview_policy_decide(&policy, &in), "resting"));
        in.now_us = ended_at + rest;
        CHECK(preview_policy_decide(&policy, &in).action
              == PREVIEW_ACTION_EXTEND);
    }
    /* The dropped preview (a stylesheet rebuild) rests as well. */
    in.live = false;
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    in.now_us = policy.rest_until_us - 1;
    CHECK(is_none(preview_policy_decide(&policy, &in), "resting"));

    /* 5. A first preview and its refreshes are never held, but what they
       cost delays the first extension. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    in.now_us = 1000000;
    CHECK(attempt_costing(&policy, &in, COST, 500, true, false).action
          == PREVIEW_ACTION_FIRST);
    in.parsed_bytes += PREVIEW_POLICY_REFRESH_BYTES;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_REFRESH && !d.resting);
    CHECK(attempt_costing(&policy, &in, COST, 900, true, true).action
          == PREVIEW_ACTION_REFRESH);
    painted_at = in.now_us;
    in.reader_y = 700;
    preview_policy_observe(&policy, &in);
    CHECK(policy.phase == PREVIEW_PHASE_FOLLOWING);
    in.now_us = painted_at + rest - 1;
    CHECK(is_none(preview_policy_decide(&policy, &in), "resting"));
    in.now_us = painted_at + rest;
    CHECK(preview_policy_decide(&policy, &in).action
          == PREVIEW_ACTION_EXTEND);

    /* 6. A clock that went backwards costs nothing; a huge cost
       saturates rather than wrapping to no rest. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    in.now_us = 1000000;
    (void) attempt(&policy, &in, 1200, true, true);
    in.reader_y = 1000;
    preview_policy_observe(&policy, &in);
    d = preview_policy_decide(&policy, &in);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes, 1000000);
    preview_policy_failed(&policy, 400000);
    in.now_us = 400000;
    CHECK(policy.rest_until_us == 400000
          && preview_policy_decide(&policy, &in).action
                 == PREVIEW_ACTION_EXTEND);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes, 0);
    preview_policy_failed(&policy, UINT64_MAX / 2u + 1u);
    in.now_us = UINT64_MAX - 1u;
    CHECK(policy.rest_until_us == UINT64_MAX
          && is_none(preview_policy_decide(&policy, &in), "resting"));
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   UINT64_MAX - 10u);
    preview_policy_failed(&policy, UINT64_MAX - 5u);
    CHECK(policy.rest_until_us == UINT64_MAX);
    return 0;
}

int main(void)
{
    if (test_rest() != 0) return 1;
    /* 7. Everything else, with attempts that cost nothing. */
    test_now = UINT64_C(1) << 50;
    PreviewPolicy policy;

    /* First paint, then first-screen refreshes on 16 KiB growth, at most
       three, never shallower than the preview on screen. */
    preview_policy_init(&policy);
    CHECK(preview_policy_awaiting_first(&policy));
    PreviewPolicyInput in = input_at(10000, 60, 0);
    PreviewDecision d = attempt(&policy, &in, 300, true, false);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.limit_y == BASE
          && policy.phase == PREVIEW_PHASE_FIRST_SCREEN
          && !preview_policy_awaiting_first(&policy));
    in.parsed_bytes = 20000;
    CHECK(preview_policy_decide(&policy, &in).action == PREVIEW_ACTION_NONE);
    in.parsed_bytes = 10000 + PREVIEW_POLICY_REFRESH_BYTES;
    d = attempt(&policy, &in, 500, true, false);
    CHECK(d.action == PREVIEW_ACTION_REFRESH && d.limit_y == 3 * VIEWPORT
          && policy.refreshes == 1);
    in.parsed_bytes += PREVIEW_POLICY_REFRESH_BYTES;
    in.live_content_end_y = 900;
    d = attempt(&policy, &in, 920, true, false);
    CHECK(d.action == PREVIEW_ACTION_REFRESH && d.limit_y == 900);
    in.parsed_bytes += PREVIEW_POLICY_REFRESH_BYTES;
    CHECK(attempt(&policy, &in, 920, true, false).action
          == PREVIEW_ACTION_REFRESH);
    /* Out of refreshes: settled. */
    CHECK(policy.phase == PREVIEW_PHASE_SETTLED);
    in.parsed_bytes += PREVIEW_POLICY_REFRESH_BYTES;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "settled") == 0);

    /* A filled first screen settles at once. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    CHECK(attempt(&policy, &in, 408, true, true).action
          == PREVIEW_ACTION_FIRST
          && policy.phase == PREVIEW_PHASE_SETTLED);

    /* The reader scrolls: followed. A truncated preview extends at once,
       through the screens after theirs and at least twice as deep. */
    in.reader_y = 200;
    d = attempt(&policy, &in, 1200, true, true);
    CHECK(policy.phase == PREVIEW_PHASE_FOLLOWING
          && d.action == PREVIEW_ACTION_EXTEND
          && d.limit_y == 200 + 3 * VIEWPORT && policy.extensions == 1);
    /* Far enough ahead: nothing. */
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "ahead") == 0);
    /* Within two screens of the end: deeper, reader + 3 screens vs twice
       the content, whichever is more. */
    in.reader_y = 700;
    d = attempt(&policy, &in, 2400, true, true);
    CHECK(d.action == PREVIEW_ACTION_EXTEND && d.limit_y == 2 * 1200);
    in.reader_y = 2300;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND
          && d.limit_y == 2 * 2400);

    /* Once it covers everything parsed, bytes alone do not earn a layout:
       new rendering elements must close too. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    (void) attempt(&policy, &in, 400, false, true);
    in.reader_y = 300;
    preview_policy_observe(&policy, &in);
    in.parsed_bytes += 64 * 1024;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE
          && strcmp(d.reason, "no-content") == 0);
    in.closed_content_elements += PREVIEW_POLICY_EXTENSION_ELEMENTS;
    d = attempt(&policy, &in, 400, false, true);
    /* It laid out nothing new (hidden markup): the next needs twice the
       elements; one that does lay out more resets that. */
    CHECK(d.action == PREVIEW_ACTION_EXTEND
          && policy.extension_elements
                 == 2 * PREVIEW_POLICY_EXTENSION_ELEMENTS);
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    in.closed_content_elements += PREVIEW_POLICY_EXTENSION_ELEMENTS;
    CHECK(preview_policy_decide(&policy, &in).action
          == PREVIEW_ACTION_NONE);
    in.closed_content_elements += PREVIEW_POLICY_EXTENSION_ELEMENTS;
    CHECK(attempt(&policy, &in, 900, false, true).action
              == PREVIEW_ACTION_EXTEND
          && policy.extension_elements == PREVIEW_POLICY_EXTENSION_ELEMENTS);

    /* The preview on screen was dropped (a stylesheet rebuild): following
       rebuilds once more body is here. */
    in.live = false;
    in.parsed_bytes += 1024;
    CHECK(preview_policy_decide(&policy, &in).action == PREVIEW_ACTION_NONE);
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND
          && d.limit_y == in.reader_y + 3 * VIEWPORT);

    /* A costly gate refused the extension (the stylesheet could not
       follow): the next waits for more body, not the very next feed. */
    preview_policy_refused(&policy, &d, in.parsed_bytes);
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE
          && strcmp(d.reason, "refused") == 0);
    in.parsed_bytes += PREVIEW_POLICY_EXTENSION_BYTES;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_failed(&policy, in.now_us);
    CHECK(!policy.refused);

    /* Extensions are bounded per navigation. */
    policy.extensions = PREVIEW_POLICY_EXTENSION_LIMIT;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE
          && strcmp(d.reason, "extensions") == 0);

    /* A failed first attempt leaves it available; repeated checks without
       new input are capped, and growth reopens them. */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    for (unsigned i = 0; i < PREVIEW_POLICY_CHECK_LIMIT; i++) {
        d = preview_policy_decide(&policy, &in);
        CHECK(d.action == PREVIEW_ACTION_FIRST);
        preview_policy_note_check(&policy, &d);
        preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
        CHECK(preview_policy_decide(&policy, &in).action
              == PREVIEW_ACTION_NONE);
        preview_policy_failed(&policy, in.now_us);
        CHECK(preview_policy_awaiting_first(&policy));
    }
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "checks") == 0);
    preview_policy_reopen_checks(&policy);
    CHECK(preview_policy_decide(&policy, &in).action == PREVIEW_ACTION_FIRST);
    policy.checks = PREVIEW_POLICY_CHECK_LIMIT;
    in.parsed_bytes += PREVIEW_POLICY_REFRESH_BYTES;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.fresh);

    /* An attempt that laid out but showed nothing (a header of boxes and
       unresolved image slots): the same prefix would show the same nothing,
       so the next waits for more rendering elements, doubled each time,
       however many bytes (a megabyte inline script adds no element)
       arrive -- unless the parsed body doubles. */
    preview_policy_init(&policy);
    in = input_at(100000, 60, 0);
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, false,
                         in.now_us);
    CHECK(preview_policy_awaiting_first(&policy)
          && policy.empty_attempts == 1
          && policy.empty_wait_elements == PREVIEW_POLICY_EMPTY_ELEMENTS);
    in.parsed_bytes += 4 * PREVIEW_POLICY_REFRESH_BYTES;
    in.closed_content_elements += PREVIEW_POLICY_EMPTY_ELEMENTS - 1;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "empty") == 0);
    in.closed_content_elements += 1;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.fresh && d.limit_y == BASE);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, false,
                         in.now_us);
    CHECK(policy.empty_wait_elements == 2 * PREVIEW_POLICY_EMPTY_ELEMENTS);
    /* Bytes alone, short of doubling the body, never retry. */
    size_t empty_at = in.parsed_bytes;
    in.parsed_bytes = 2 * empty_at - 1;
    in.closed_content_elements += 2 * PREVIEW_POLICY_EMPTY_ELEMENTS - 1;
    for (unsigned i = 0; i < 8; i++) {
        d = preview_policy_decide(&policy, &in);
        CHECK(d.action == PREVIEW_ACTION_NONE
              && strcmp(d.reason, "empty") == 0);
    }
    in.parsed_bytes = 2 * empty_at;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.fresh);
    /* One that shows content paints as before; the backoff no longer
       applies once the first screen is out of the NONE phase... */
    (void) attempt(&policy, &in, 408, true, true);
    CHECK(policy.phase == PREVIEW_PHASE_SETTLED);
    /* ...and the doubling is bounded. */
    preview_policy_init(&policy);
    in = input_at(100000, 60, 0);
    for (unsigned i = 0; i < 40; i++) {
        d = preview_policy_decide(&policy, &in);
        CHECK(d.action == PREVIEW_ACTION_FIRST);
        preview_policy_note_check(&policy, &d);
        preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
        preview_policy_empty(&policy, &d, in.closed_content_elements, false,
                         in.now_us);
        CHECK(policy.empty_wait_elements
              <= PREVIEW_POLICY_EMPTY_ELEMENTS_LIMIT);
        in.closed_content_elements += policy.empty_wait_elements;
    }
    CHECK(policy.empty_wait_elements == PREVIEW_POLICY_EMPTY_ELEMENTS_LIMIT);
    /* An empty attempt that covered the first screen (it reached its
       limit) is laid out again at the refresh depth at once, with no new
       input and after earlier empty attempts: content past the cut can
       paint into the first screen (cnn.com's positioned headline). */
    preview_policy_init(&policy);
    in = input_at(100000, 60, 0);
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.limit_y == BASE && d.deepens);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, false,
                         in.now_us);
    in.closed_content_elements += PREVIEW_POLICY_EMPTY_ELEMENTS;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.limit_y == BASE);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, true,
                         in.now_us);
    CHECK(policy.deep_first && policy.empty_attempts == 1);
    policy.checks = PREVIEW_POLICY_CHECK_LIMIT;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.fresh && !d.deepens
          && d.limit_y == 3 * VIEWPORT);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    /* Covered and empty at that depth too: it waits for the body to
       double, however many elements, and stays that deep. */
    preview_policy_empty(&policy, &d, in.closed_content_elements, true,
                         in.now_us);
    CHECK(policy.empty_attempts == 2 && !policy.deep_retry);
    in.closed_content_elements += PREVIEW_POLICY_EMPTY_ELEMENTS_LIMIT - 1;
    in.parsed_bytes = 2 * 100000 - 1;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "empty") == 0);
    in.parsed_bytes += 1;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && d.limit_y == 3 * VIEWPORT);
    /* A deeper first attempt that paints settles as before. */
    (void) attempt(&policy, &in, 3 * VIEWPORT, true, true);
    CHECK(policy.phase == PREVIEW_PHASE_SETTLED);
    /* A covered first screen whose base depth is already the refresh
       depth is not laid out again. */
    preview_policy_init(&policy);
    in = input_at(100000, 60, 0);
    in.base_limit_y = 3 * VIEWPORT;
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_FIRST && !d.deepens);
    preview_policy_note_check(&policy, &d);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, true,
                         in.now_us);
    CHECK(!policy.deep_first && policy.empty_attempts == 1);
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_NONE && strcmp(d.reason, "empty") == 0);
    /* An empty extension is an ordinary failure (no first-screen wait). */
    preview_policy_init(&policy);
    in = input_at(10000, 60, 0);
    (void) attempt(&policy, &in, 1200, true, true);
    in.reader_y = 1000;
    preview_policy_observe(&policy, &in);
    d = preview_policy_decide(&policy, &in);
    CHECK(d.action == PREVIEW_ACTION_EXTEND);
    preview_policy_attempt_started(&policy, &d, in.parsed_bytes,
                                   in.now_us);
    preview_policy_empty(&policy, &d, in.closed_content_elements, false,
                         in.now_us);
    CHECK(!policy.building && policy.empty_attempts == 0);

    /* Given up under memory pressure: nothing more, ever. */
    preview_policy_abandon(&policy);
    CHECK(!preview_policy_awaiting_first(&policy));
    in.reader_y = 5000;
    preview_policy_observe(&policy, &in);
    d = preview_policy_decide(&policy, &in);
    CHECK(policy.phase == PREVIEW_PHASE_ABANDONED
          && d.action == PREVIEW_ACTION_NONE
          && strcmp(d.reason, "abandoned") == 0);

    puts("preview-policy-tests status=PASS");
    return 0;
}
