/* CSS animations: the values of the animation properties, the frames kept
   of a @keyframes rule, and each document's running animations as a layer
   of the cascade (style_animations.h). Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"
#include "style_animations.h"

/* More on one element than any page means; the rest never start. */
#define ANIMATION_ITEM_LIMIT 256u
/* Changes due within this much of one another repaint once. */
#define ANIMATION_COALESCE_MS 100.0
#define ANIMATION_BUCKETS_MIN 16u

enum { ANIMATION_FILL_FORWARDS = 1, ANIMATION_FILL_BACKWARDS = 2 };
enum { ANIMATION_REVERSE = 1, ANIMATION_ALTERNATE = 2 };
enum { ANIMATION_TIME, ANIMATION_NO_TIMELINE, ANIMATION_SCROLL };
enum { ANIMATION_BEFORE, ANIMATION_ACTIVE, ANIMATION_AFTER };

/* One item of the comma-separated lists. */
typedef struct {
    const char *name;
    size_t name_length;
    double duration, delay;   /* ms */
    double iterations;        /* negative: endless */
    const char *timing;       /* NULL: ease */
    size_t timing_length;
    const char *timeline_text;
    size_t timeline_length;
    uint8_t direction, fill, timeline;
    bool paused, name_quoted;
} AnimationParts;

static const AnimationParts animation_initial = {
    .name = "none", .name_length = 4, .iterations = 1.0
};

/* Its text needs a buffer the rest of the parse should not carry. */
__attribute__((noinline))
static bool animation_timing_valid(const char *text, size_t length)
{
    char serialized[STYLE_TIMING_FUNCTION_CAPACITY];
    return style_timing_function(text, length, serialized,
                                 sizeof(serialized));
}

static int animation_keyword(const char *text, size_t length,
                             const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (span_case_equal(text, length, words[i])) return (int) i;
    return -1;
}

/* Indexed by the ANIMATION_REVERSE, _ALTERNATE and _FILL bits. */
static const char *const animation_directions[] = {
    "normal", "reverse", "alternate", "alternate-reverse"
};
static const char *const animation_fills[] = {
    "none", "forwards", "backwards", "both"
};

/* One item of longhand `kind`. */
static bool animation_component(StyleTransitionKind kind, const char *text,
                                size_t length, AnimationParts *parts)
{
    static const char *const states[] = {"running", "paused"};
    int word;
    if (length == 0) return false;
    switch (kind) {
    case STYLE_ANIMATION_NAME:
        parts->name_quoted = false;
        if (text[0] == '"' || text[0] == '\'') {
            if (length < 2 || text[length - 1] != text[0]) return false;
            text++;
            length -= 2;
            parts->name_quoted = true;
        } else {
            for (size_t i = 0; i < length; i++) {
                unsigned char c = (unsigned char) text[i];
                if (!(isalpha(c) || c == '-' || c == '_' || c == '\\'
                      || c >= 0x80
                      || (i != 0 && (isdigit(c) || text[i - 1] == '\\'))))
                    return false;
            }
            if (transition_value_is_css_wide(text, length)) return false;
        }
        parts->name = text;
        parts->name_length = length;
        return length < STYLE_SELECTOR_CHUNK_MAX_BYTES;
    case STYLE_ANIMATION_DURATION:
        if (span_case_equal(text, length, "auto")) {
            parts->duration = 0.0;
            return true;
        }
        return transition_time_ms(text, length, &parts->duration)
            && parts->duration >= 0.0;
    case STYLE_ANIMATION_DELAY:
        return transition_time_ms(text, length, &parts->delay);
    case STYLE_ANIMATION_TIMING:
        parts->timing = text;
        parts->timing_length = length;
        return animation_timing_valid(text, length);
    case STYLE_ANIMATION_ITERATIONS:
        if (span_case_equal(text, length, "infinite")) {
            parts->iterations = -1.0;
            return true;
        }
        return timing_number(text, length, false, &parts->iterations)
            && parts->iterations >= 0.0;
    case STYLE_ANIMATION_DIRECTION:
        word = animation_keyword(text, length, animation_directions, 4);
        parts->direction = (uint8_t) word;
        return word >= 0;
    case STYLE_ANIMATION_FILL:
        word = animation_keyword(text, length, animation_fills, 4);
        parts->fill = (uint8_t) word;
        return word >= 0;
    case STYLE_ANIMATION_PLAY_STATE:
        word = animation_keyword(text, length, states, 2);
        parts->paused = word == 1;
        return word >= 0;
    case STYLE_ANIMATION_TIMELINE:
        parts->timeline_text = text;
        parts->timeline_length = length;
        parts->timeline = span_case_equal(text, length, "auto")
            ? ANIMATION_TIME
            : span_case_equal(text, length, "none")
            ? ANIMATION_NO_TIMELINE : ANIMATION_SCROLL;
        return true;
    default:
        return false;
    }
}

/* One item of the shorthand: every keyword goes to the first longhand that
   takes it, the name last. */
static bool animation_shorthand_item(const char *text, size_t length,
                                     AnimationParts *parts)
{
    unsigned taken = 0;
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(text, length, &cursor, &start, &end)) {
        unsigned kind = STYLE_ANIMATION_DURATION;
        for (; kind <= STYLE_ANIMATION_PLAY_STATE + 1u; kind++) {
            unsigned as = kind > STYLE_ANIMATION_PLAY_STATE
                ? STYLE_ANIMATION_NAME : kind;
            if ((taken & (1u << as)) != 0
                || (as == STYLE_ANIMATION_DURATION
                    && span_case_equal(text + start, end - start, "auto")))
                continue;
            /* A refused component leaves its field to the next one. */
            AnimationParts kept = *parts;
            if (animation_component((StyleTransitionKind) as, text + start,
                                    end - start, parts)) {
                taken |= 1u << as;
                break;
            }
            *parts = kept;
        }
        if (kind > STYLE_ANIMATION_PLAY_STATE + 1u) return false;
    }
    return taken != 0;
}

/* Sets the fields item `index` of a declaration's list gives, the list
   repeating as often as it must. */
static bool animation_item_at(StyleTransitionKind kind, const char *text,
                              size_t length, size_t index,
                              AnimationParts *parts)
{
    for (;;) {
        size_t cursor = 0, start = 0, end = 0, items = 0;
        while (style_next_top_level(text, length, ',', &cursor, &start,
                                    &end)) {
            if (items++ != index) continue;
            return kind == STYLE_ANIMATION_SHORTHAND
                ? animation_shorthand_item(text + start, end - start, parts)
                : animation_component(kind, text + start, end - start, parts);
        }
        if (items == 0) return false;
        index %= items;
    }
}

static size_t animation_list_count(const char *text, size_t length)
{
    size_t cursor = 0, start = 0, end = 0, items = 0;
    while (style_next_top_level(text, length, ',', &cursor, &start, &end))
        items++;
    return items;
}

__attribute__((noinline))
bool style_animation_value_valid(StyleTransitionKind kind, const char *text,
                                 size_t length)
{
    size_t items = animation_list_count(text, length);
    if (items == 0 || items > ANIMATION_ITEM_LIMIT) return false;
    for (size_t i = 0; i < items; i++) {
        AnimationParts parts = animation_initial;
        if (!animation_item_at(kind, text, length, i, &parts)) return false;
    }
    return true;
}

/* ---- @keyframes ---- */

/* Whether a declaration moves a box out of the one around it, or leaves it
   no size. */
static TILEFINCH_OUT_OF_LINE bool keyframe_takes_away(
    const char *name, size_t name_length, const char *value,
    size_t value_length)
{
    bool moves = style_word_set(name, name_length,
                                "left|right|top|bottom|margin-left"
                                "|margin-right|margin-top|margin-bottom"
                                "|text-indent") != 0;
    bool sizes = style_word_set(name, name_length,
                                "width|height|max-width|max-height"
                                "|font-size|scale") != 0;
    bool shifts = span_case_equal(name, name_length, "transform")
        || span_case_equal(name, name_length, "translate");
    if (!moves && !sizes && !shifts) return false;
    for (size_t at = 0; at < value_length; at++) {
        if (!isdigit((unsigned char) value[at])) continue;
        size_t start = at;
        double number = 0.0;
        while (at < value_length && (isdigit((unsigned char) value[at])
                                     || value[at] == '.')) at++;
        if (!timing_number(value + start, at - start, false, &number))
            return false;
        bool percent = at < value_length && value[at] == '%';
        bool less = start != 0 && value[start - 1] == '-';
        if (sizes) return number == 0.0;
        if (percent) {
            if (number >= 100.0) return true;
        } else if (moves && less && number >= 40.0) return true;
        if (moves) return false;
        /* The rest of the unit. */
        while (at < value_length && isalpha((unsigned char) value[at])) at++;
    }
    return shifts && value_length >= 8u
        && strncasecmp(value, "scale(0)", 8) == 0;
}

/* A block's text as bits: which of the ways to be invisible it leaves on. */
static bool keyframes_hidden(const char *text, size_t length)
{
    unsigned hidden = 0;
    for (size_t at = 0; at < length;) {
        size_t end = find_declaration_end(text, length, at);
        const char *colon = memchr(text + at, ':', end - at);
        if (colon != NULL) {
            const char *name = text + at, *value = colon + 1;
            size_t name_length = (size_t) (colon - name);
            size_t value_length = (size_t) (text + end - value);
            trim(&name, &name_length);
            trim(&value, &value_length);
            double number = 1.0;
            unsigned bit = 0;
            bool on = false;
            if (span_case_equal(name, name_length, "opacity")) {
                bit = 1u;
                if (value_length != 0 && value[value_length - 1] == '%')
                    value_length--;
                on = timing_number(value, value_length, false, &number)
                    && number <= 0.0;
            } else if (span_case_equal(name, name_length, "visibility")) {
                bit = 2u;
                on = span_case_equal(value, value_length, "hidden");
            } else if (span_case_equal(name, name_length, "display")) {
                bit = 4u;
                on = span_case_equal(value, value_length, "none");
            } else if (keyframe_takes_away(name, name_length, value,
                                           value_length)) {
                bit = 8u;
                on = true;
            }
            hidden = on ? hidden | bit : hidden & ~bit;
        }
        at = end + (end < length);
    }
    return hidden != 0;
}

/* Copies the declarations a frame can set. */
static size_t keyframes_copy(const char *text, size_t length, char *output)
{
    size_t used = 0;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        const char *item = text + at;
        size_t item_length = end - at;
        trim(&item, &item_length);
        if (memchr(item, ':', item_length) != NULL
            && !declaration_is_important(item, item_length)
            && !(item_length > 9 && strncasecmp(item, "animation", 9) == 0)
            && !(item_length > 17
                 && strncasecmp(item, "-webkit-animation", 17) == 0)) {
            memcpy(output + used, item, item_length);
            used += item_length;
            output[used++] = ';';
        }
        at = end + (end < length);
    }
    return used;
}

/* Copies the frames that name `offset`, or, for a negative one, the first
   frame that can be seen. */
static size_t keyframes_collect(const char *body, size_t length,
                                double offset, char *output)
{
    size_t used = 0;
    double best = 2.0;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(body, length, at);
        size_t open = at;
        while (open < length && body[open] != '{') open++;
        if (open >= length) break;
        size_t close = find_matching_brace(body, open, length);
        size_t cursor = 0, start = 0, end = 0;
        while (style_next_top_level(body + at, open - at, ',', &cursor,
                                    &start, &end)) {
            const char *key = body + at + start;
            size_t key_length = end - start;
            double at_offset = -1.0;
            trim(&key, &key_length);
            if (span_case_equal(key, key_length, "from")) at_offset = 0.0;
            else if (span_case_equal(key, key_length, "to")) at_offset = 1.0;
            else if (key_length > 1 && key[key_length - 1] == '%'
                     && timing_number(key, key_length - 1, false, &at_offset))
                at_offset /= 100.0;
            if (at_offset < 0.0 || at_offset > 1.0) continue;
            if (offset >= 0.0) {
                if (at_offset != offset) continue;
                /* Once, however often the list repeats the key: the buffer
                   holds one copy of each frame for each end. */
                used += keyframes_copy(body + open + 1, close - open - 1,
                                       output + used);
                break;
            } else if (at_offset < best
                       && !keyframes_hidden(body + open + 1,
                                            close - open - 1)) {
                best = at_offset;
                used = keyframes_copy(body + open + 1, close - open - 1,
                                      output);
            }
        }
        at = close + (close < length);
    }
    return used;
}

/* The value kept: a digit whose bits say whether the first and the last
   frame are invisible, then the first frame, the last and one that can be
   seen, each ended by a \x01. */
bool stylesheet_add_keyframes(Stylesheet *sheet, const char *name,
                              size_t name_length, const char *body,
                              size_t body_length)
{
    trim(&name, &name_length);
    AnimationParts parts = animation_initial;
    unsigned order = sheet->next_order++;
    if (!animation_component(STYLE_ANIMATION_NAME, name, name_length, &parts)
        || (name[0] != '"' && name[0] != '\''
            && span_case_equal(name, name_length, "none"))) return true;
    sheet->has_motion_keyframes = true;
    /* A frame may name both ends; a third copy is the visible one. */
    if (body_length > UINT16_MAX) return true;
    char *text = budget_alloc_mul_add(sheet->budget, body_length, 3u, 8u);
    if (text == NULL) return false;
    size_t used = 1;
    size_t from = used;
    used += keyframes_collect(body, body_length, 0.0, text + used);
    unsigned hidden = keyframes_hidden(text + from, used - from) ? 1u : 0u;
    style_sparse_note_inline(sheet, text + from, used - from);
    text[used++] = '\x01';
    size_t to = used;
    used += keyframes_collect(body, body_length, 1.0, text + used);
    if (keyframes_hidden(text + to, used - to)) hidden |= 2u;
    style_sparse_note_inline(sheet, text + to, used - to);
    text[used++] = '\x01';
    size_t seen = used;
    if (hidden != 0)
        used += keyframes_collect(body, body_length, -1.0, text + used);
    style_sparse_note_inline(sheet, text + seen, used - seen);
    text[0] = (char) ('0' + hidden);
    bool kept = stylesheet_add_motion_rule(
        sheet, parts.name, parts.name_length, STYLE_KEYFRAMES, text, used, 0,
        order <= (UINT_MAX >> 8) ? order << 8 : UINT_MAX, false, PSEUDO_NONE);
    budget_free(sheet->budget, text);
    return kept;
}

/* The @keyframes rule `name` names for an element: the nearest tree that
   defines it, beginning with the one the element hosts, whose :host rules
   can have named it. */
static const StyleTransitionRule *animation_keyframes(
    const Stylesheet *sheet, const lxb_dom_node_t *node, const char *name)
{
    size_t length = strlen(name);
    if (!sheet->animation_rules_linked)
        style_motion_rules_link((Stylesheet *) sheet);
    bool linked = sheet->transition_rule_count <= UINT16_MAX;
    size_t first = linked ? sheet->first_keyframes_rule : 0;
    if (first >= sheet->transition_rule_count) return NULL;
    const lxb_dom_node_t *carrier = document_shadow_carrier_of_host(node);
    if (carrier == NULL) carrier = document_shadow_carrier_containing(node);
    for (unsigned depth = 0; depth < 256u; depth++) {
        const StyleTransitionRule *best = NULL;
        for (size_t i = first, step = 1u;
             step != 0 && i < sheet->transition_rule_count; i += step) {
            const StyleTransitionRule *rule = &sheet->transition_rules[i];
            if (linked) step = rule->next_motion;
            if (rule->kind == STYLE_KEYFRAMES
                && rule->selector_length == length
                && memcmp(rule->selector, name, length) == 0
                && style_rule_in_tree(sheet, rule->order >> 8, carrier)
                && transition_rule_later(rule, best)) best = rule;
        }
        if (best != NULL || carrier == NULL) return best;
        carrier = carrier == document_shadow_carrier_of_host(node)
            ? document_shadow_carrier_containing(node)
            : document_shadow_carrier_containing(carrier->parent);
    }
    return NULL;
}

/* ---- The document's animations ---- */

enum {
    ANIMATION_CLOCKED = 1,   /* start is set */
    ANIMATION_HELD = 2,      /* paused: hold is its time */
    ANIMATION_STARTED = 4,
    ANIMATION_ENDED = 8,
    ANIMATION_PAUSED = 16
};

typedef struct {
    char *name;              /* in the block that holds the items */
    double delay, duration, iterations;
    double start, hold;
    double reported;         /* iterations already told of */
    uint8_t direction, fill, timeline, flags, phase;
} AnimationItem;

struct StyleAnimationEntry {
    StyleAnimationEntry *next, *chain;
    lxb_dom_node_t *node;
    AnimationItem *items;
    size_t item_count, items_size;
    char *text;
    size_t text_length, text_capacity;
    uint8_t pseudo;
    /* Out of the table: kept until its cancel events have left. */
    bool dead;
    /* What service->rendered said in the generation it names. */
    bool rendered;
    uint32_t rendered_generation;
};

static bool animation_item_running(const AnimationItem *item)
{
    return (item->flags & (ANIMATION_CLOCKED | ANIMATION_ENDED))
        == ANIMATION_CLOCKED;
}

static double animation_span(const AnimationItem *item)
{
    return item->iterations < 0.0
        ? (item->duration > 0.0 ? INFINITY : 0.0)
        : item->duration * item->iterations;
}

static uint8_t animation_phase_at(const AnimationItem *item, double time)
{
    return time < item->delay ? ANIMATION_BEFORE
        : time < item->delay + animation_span(item) ? ANIMATION_ACTIVE
        : ANIMATION_AFTER;
}

/* The declarations an item gives in its phase: up to two spans. */
static void animation_piece(const Stylesheet *sheet,
                            const lxb_dom_node_t *node,
                            const AnimationItem *item, const char *text[2],
                            size_t length[2])
{
    static const char still[] = "transform:none;";
    text[0] = text[1] = "";
    length[0] = length[1] = 0;
    if (item->timeline == ANIMATION_NO_TIMELINE
        || (item->phase == ANIMATION_BEFORE
            && (item->fill & ANIMATION_FILL_BACKWARDS) == 0)
        || (item->phase == ANIMATION_AFTER
            && (item->fill & ANIMATION_FILL_FORWARDS) == 0)) return;
    const StyleTransitionRule *rule =
        animation_keyframes(sheet, node, item->name);
    if (rule == NULL) return;
    const char *part[3];
    size_t size[3];
    const char *at = rule->value + 1, *stop = rule->value + rule->value_length;
    for (unsigned i = 0; i < 3; i++) {
        const char *mark = i == 2 ? NULL
            : memchr(at, '\x01', (size_t) (stop - at));
        part[i] = at;
        size[i] = (size_t) ((mark == NULL ? stop : mark) - at);
        at = mark == NULL ? stop : mark + 1;
    }
    /* The direction of the iteration shown. */
    bool reverse = (item->direction & ANIMATION_REVERSE) != 0;
    bool first = item->phase == ANIMATION_BEFORE
        || (item->iterations == 0.0 && item->phase == ANIMATION_AFTER);
    if (!first && (item->flags & ANIMATION_PAUSED) != 0
        && (item->flags & ANIMATION_HELD) != 0 && item->hold == 0.0
        && item->duration > 0.0
        && item->phase == ANIMATION_ACTIVE)
        first = -item->delay / item->duration < 0.5;
    if (!first && (item->direction & ANIMATION_ALTERNATE) != 0
        && item->iterations > 0.0
        && fmod(ceil(item->iterations), 2.0) == 0.0) reverse = !reverse;
    unsigned end = first == reverse ? 1u : 0u;
    /* An animation that never stays at a frame nobody can see is shown at
       one they can. */
    if (!first && ((unsigned) (rule->value[0] - '0') & (1u << end)) != 0
        && item->phase == ANIMATION_ACTIVE
        && (item->iterations < 0.0
            || (item->fill & ANIMATION_FILL_FORWARDS) == 0)) end = 2u;
    text[0] = part[end];
    length[0] = size[end];
    if (end == 2u) {
        text[1] = STYLE_ANIMATION_STILL;
        length[1] = sizeof(STYLE_ANIMATION_STILL) - 1u;
    }
    if (item->timeline == ANIMATION_SCROLL && length[0] != 0) {
        text[1] = still;
        length[1] = sizeof(still) - 1u;
    }
}

/* Whether the entry's text is what its items give now; with `write`, makes
   it so. */
static bool animation_compose(StyleAnimations *animations,
                              const Stylesheet *sheet,
                              StyleAnimationEntry *entry, bool write)
{
    size_t used = 0;
    bool same = true;
    for (unsigned pass = 0; pass < 2; pass++) {
        size_t total = 0;
        for (size_t i = 0; i < entry->item_count; i++) {
            const char *text[2];
            size_t length[2];
            animation_piece(sheet, entry->node, &entry->items[i], text,
                            length);
            for (unsigned k = 0; k < 2; k++) {
                if (pass != 0)
                    memcpy(entry->text + total, text[k], length[k]);
                else if (same)
                    same = length[k] <= entry->text_length - total
                        && memcmp(entry->text + total, text[k],
                                  length[k]) == 0;
                if (length[k] > SIZE_MAX / 2u - total) return same;
                total += length[k];
            }
        }
        used = total;
        if (pass != 0) break;
        same = same && total == entry->text_length;
        if (same || !write) return same;
        if (total > entry->text_capacity) {
            char *grown = budget_realloc(animations->budget, entry->text,
                                         total);
            if (grown == NULL) return true;
            entry->text = grown;
            entry->text_capacity = total;
        }
    }
    entry->text_length = used;
    return false;
}

static size_t animation_bucket(const StyleAnimations *animations,
                               const lxb_dom_node_t *node)
{
    return (size_t) (((uintptr_t) node >> 4) * UINT32_C(2654435761) >> 7)
        & (animations->bucket_count - 1u);
}

static StyleAnimationEntry *animation_find(const StyleAnimations *animations,
                                           const lxb_dom_node_t *node,
                                           PseudoElement pseudo)
{
    if (animations == NULL || animations->count == 0) return NULL;
    StyleAnimationEntry *entry =
        animations->buckets[animation_bucket(animations, node)];
    while (entry != NULL
           && (entry->node != node || entry->pseudo != (uint8_t) pseudo))
        entry = entry->chain;
    return entry;
}

static void animation_entry_free(StyleAnimations *animations,
                                 StyleAnimationEntry *entry)
{
    budget_free(animations->budget, entry->items);
    budget_free(animations->budget, entry->text);
    budget_free(animations->budget, entry);
}

void style_animations_destroy(StyleAnimations *animations)
{
    for (StyleAnimationEntry *entry = animations->first; entry != NULL;) {
        StyleAnimationEntry *next = entry->next;
        animation_entry_free(animations, entry);
        entry = next;
    }
    budget_free(animations->budget, animations->buckets);
    animations->buckets = NULL;
    animations->bucket_count = animations->count = 0;
    animations->first = animations->last = NULL;
}

/* Takes an entry out of the table. */
static void animation_kill(StyleAnimations *animations,
                           StyleAnimationEntry *entry)
{
    StyleAnimationEntry **link =
        &animations->buckets[animation_bucket(animations, entry->node)];
    while (*link != entry) link = &(*link)->chain;
    *link = entry->chain;
    entry->chain = NULL;
    entry->dead = true;
    animations->count--;
}

void style_animations_node_removed(StyleAnimations *animations,
                                   const lxb_dom_node_t *node)
{
    if (animations->first == NULL) return;
    for (unsigned dead = 0; animations->count != 0 && !dead;) {
        StyleAnimationEntry *entry =
            animations->buckets[animation_bucket(animations, node)];
        while (entry != NULL && entry->node != node) entry = entry->chain;
        if (entry == NULL) dead = 1;
        else animation_kill(animations, entry);
    }
    /* What waits to be told of goes with it. */
    for (StyleAnimationEntry *entry = animations->first; entry != NULL;
         entry = entry->next)
        if (entry->dead && entry->node == node) entry->node = NULL;
}

static bool animations_grow(StyleAnimations *animations)
{
    if (animations->count < animations->bucket_count) return true;
    size_t count = animations->bucket_count == 0
        ? ANIMATION_BUCKETS_MIN : animations->bucket_count * 2u;
    StyleAnimationEntry **buckets = budget_calloc(
        animations->budget, count, sizeof(*buckets));
    if (buckets == NULL) return animations->bucket_count != 0;
    budget_free(animations->budget, animations->buckets);
    animations->buckets = buckets;
    animations->bucket_count = count;
    for (StyleAnimationEntry *entry = animations->first; entry != NULL;
         entry = entry->next) {
        if (entry->dead) continue;
        size_t at = animation_bucket(animations, entry->node);
        entry->chain = buckets[at];
        buckets[at] = entry;
    }
    return true;
}

static StyleAnimationEntry *animation_append(StyleAnimations *animations,
                                             lxb_dom_node_t *node,
                                             PseudoElement pseudo, bool dead)
{
    if (!dead && !animations_grow(animations)) return NULL;
    StyleAnimationEntry *entry = budget_calloc(animations->budget, 1,
                                               sizeof(*entry));
    if (entry == NULL) return NULL;
    entry->node = node;
    entry->pseudo = (uint8_t) pseudo;
    entry->dead = dead;
    if (animations->last == NULL) animations->first = entry;
    else animations->last->next = entry;
    animations->last = entry;
    if (!dead) {
        size_t at = animation_bucket(animations, node);
        entry->chain = animations->buckets[at];
        animations->buckets[at] = entry;
        animations->count++;
    }
    return entry;
}

/* The element's animations as its winning declarations list them, in one
   block with their names; NULL for none or no memory. */
__attribute__((noinline))
static AnimationItem *animation_items_build(const Stylesheet *sheet,
                                            lxb_dom_node_t *node,
                                            PseudoElement pseudo,
                                            Budget *budget, size_t *count,
                                            size_t *size)
{
    const StyleTransitionRule *winners[STYLE_ANIMATION_LONGHANDS] = {NULL};
    StyleTransitionRule inline_rules[STYLE_ANIMATION_LONGHANDS + 1u] = {{0}};
    style_motion_winners(sheet, node, pseudo, STYLE_ANIMATION_SHORTHAND,
                         STYLE_ANIMATION_LONGHANDS, winners, inline_rules);
    AnimationItem *items = NULL;
    *count = 0;
    for (unsigned longhand = 0; longhand < STYLE_ANIMATION_LONGHANDS;
         longhand++) {
        unsigned kind = STYLE_ANIMATION_NAME + longhand;
        char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        size_t length = 0;
        if (kind == STYLE_ANIMATION_TIMING) continue;
        const char *value = style_motion_rule_value(
            sheet, node, pseudo, winners[longhand], resolved, &length);
        StyleTransitionKind as = winners[longhand] == NULL
            ? STYLE_ANIMATION_SHORTHAND
            : (StyleTransitionKind) winners[longhand]->kind;
        if (value != NULL && !style_animation_value_valid(as, value, length))
            value = NULL;
        char *names = NULL;
        if (longhand == 0) {
            if (value == NULL) return NULL;
            *count = animation_list_count(value, length);
            if (*count > ANIMATION_ITEM_LIMIT) *count = ANIMATION_ITEM_LIMIT;
            *size = *count * sizeof(*items) + length + *count;
            items = budget_calloc(budget, 1, *size);
            if (items == NULL) return NULL;
            names = (char *) (items + *count);
        }
        for (size_t i = 0; i < *count; i++) {
            AnimationItem *item = &items[i];
            AnimationParts parts = animation_initial;
            if (value != NULL)
                (void) animation_item_at(as, value, length, i, &parts);
            switch (kind) {
            case STYLE_ANIMATION_NAME:
                /* `none` keeps its place in the lists with an empty name;
                   a quoted "none" is a real keyframes name. */
                item->name = names;
                if (parts.name_quoted
                    || !span_case_equal(parts.name, parts.name_length, "none")) {
                    memcpy(names, parts.name, parts.name_length);
                    names += parts.name_length;
                }
                *names++ = '\0';
                break;
            case STYLE_ANIMATION_DURATION:
                item->duration = parts.duration;
                break;
            case STYLE_ANIMATION_DELAY:
                item->delay = parts.delay;
                break;
            case STYLE_ANIMATION_ITERATIONS:
                item->iterations = parts.iterations;
                break;
            case STYLE_ANIMATION_DIRECTION:
                item->direction = parts.direction;
                break;
            case STYLE_ANIMATION_FILL:
                item->fill = parts.fill;
                break;
            case STYLE_ANIMATION_PLAY_STATE:
                if (parts.paused) item->flags |= ANIMATION_PAUSED;
                break;
            default:
                item->timeline = parts.timeline;
                break;
            }
        }
    }
    return items;
}

/* The phase of an animation whose clock has not begun. */
static void animation_item_reset(const StyleAnimations *animations,
                                 AnimationItem *item)
{
    item->flags &= ANIMATION_PAUSED;
    item->reported = 0.0;
    item->hold = 0.0;
    item->phase = item->timeline != ANIMATION_TIME
            || (!animations->clocked && item->delay > 0.0)
        ? ANIMATION_ACTIVE : animation_phase_at(item, 0.0);
    if ((item->flags & ANIMATION_PAUSED) != 0) item->flags |= ANIMATION_HELD;
}

/* Gives the entry its new items: one of the same name goes on where it is,
   and what is left of the old ones waits to be cancelled. */
static void animation_reconcile(StyleAnimations *animations,
                                StyleAnimationEntry *entry,
                                AnimationItem *items, size_t count,
                                size_t size)
{
    bool left = false;
    for (size_t i = 0; i < count; i++) {
        AnimationItem *item = &items[i];
        AnimationItem *old = NULL;
        for (size_t j = 0; j < entry->item_count && old == NULL; j++)
            if (entry->items[j].name != NULL
                && strcmp(entry->items[j].name, item->name) == 0)
                old = &entry->items[j];
        if (old == NULL) {
            animation_item_reset(animations, item);
            continue;
        }
        bool retimed = old->delay != item->delay
            || old->duration != item->duration
            || old->iterations != item->iterations;
        item->start = old->start;
        item->hold = old->hold;
        item->reported = old->reported;
        item->phase = old->phase;
        item->flags |= old->flags & (uint8_t) ~ANIMATION_PAUSED;
        if ((item->flags & ANIMATION_CLOCKED) == 0 && retimed)
            animation_item_reset(animations, item);
        else if (retimed)
            item->phase = animation_phase_at(
                item, (item->flags & ANIMATION_HELD) != 0
                          ? item->hold : animations->now - item->start);
        old->name = NULL;
    }
    for (size_t j = 0; j < entry->item_count; j++) {
        AnimationItem *old = &entry->items[j];
        if (old->name == NULL || !animation_item_running(old)) old->flags = 0;
        else left = true;
    }
    AnimationItem *old_items = entry->items;
    size_t old_count = entry->item_count;
    entry->items = items;
    entry->item_count = count;
    entry->items_size = size;
    StyleAnimationEntry *cancelled = left ? animation_append(
        animations, entry->node, (PseudoElement) entry->pseudo, true) : NULL;
    if (cancelled == NULL) {
        budget_free(animations->budget, old_items);
    } else {
        cancelled->items = old_items;
        cancelled->item_count = old_count;
    }
}

static bool animation_node_connected(const lxb_dom_node_t *node)
{
    while (node != NULL && node->parent != NULL) node = node->parent;
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_DOCUMENT;
}

const char *style_animation_layer(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, PseudoElement pseudo,
                                  size_t *length)
{
    StyleAnimations *animations = document_animations(node);
    if (animations == NULL) return NULL;
    if (!animations->frozen && animation_node_connected(node)) {
        size_t count = 0, size = 0;
        AnimationItem *items = animation_items_build(
            sheet, node, pseudo, animations->budget, &count, &size);
        StyleAnimationEntry *entry =
            animation_find(animations, node, pseudo);
        bool named = false;
        for (size_t i = 0; i < count && items != NULL; i++)
            named |= items[i].name[0] != '\0';
        if (!named) {
            budget_free(animations->budget, items);
            if (entry != NULL) animation_kill(animations, entry);
            return NULL;
        }
        if (entry == NULL)
            entry = animation_append(animations, node, pseudo, false);
        if (entry == NULL) {
            budget_free(animations->budget, items);
            return NULL;
        }
        animation_reconcile(animations, entry, items, count, size);
        (void) animation_compose(animations, sheet, entry, true);
    }
    return style_animation_text(sheet, node, pseudo, length);
}

const char *style_animation_text(const Stylesheet *sheet,
                                 const lxb_dom_node_t *node,
                                 PseudoElement pseudo, size_t *length)
{
    if (sheet == NULL || !sheet->has_motion_keyframes || node == NULL)
        return NULL;
    const StyleAnimationEntry *entry =
        animation_find(document_animations(node), node, pseudo);
    if (entry == NULL || entry->text_length == 0) return NULL;
    *length = entry->text_length;
    return entry->text;
}

bool style_animation_decides(const Stylesheet *sheet,
                             const lxb_dom_node_t *node, const char *property,
                             size_t length)
{
    size_t size = 0, cursor = 0, start = 0, end = 0;
    const char *text =
        style_animation_text(sheet, node, PSEUDO_NONE, &size);
    while (text != NULL && style_next_top_level(text, size, ';', &cursor,
                                                &start, &end)) {
        const char *name = text + start;
        const char *colon = memchr(name, ':', end - start);
        size_t named = colon == NULL ? 0 : (size_t) (colon - name);
        trim(&name, &named);
        if (named == 0 || named > length
            || (named < length && property[named] != '-')) continue;
        size_t same = 0;
        while (same < named
               && tolower((unsigned char) name[same]) == property[same]) same++;
        if (same == named) return true;
    }
    return false;
}

void style_animation_drop(const lxb_dom_node_t *node, PseudoElement pseudo)
{
    StyleAnimations *animations = document_animations(node);
    if (animations == NULL || animations->frozen) return;
    StyleAnimationEntry *entry = animation_find(animations, node, pseudo);
    if (entry != NULL) animation_kill(animations, entry);
}

/* ---- The clock ---- */

static bool animation_send(const StyleAnimationService *service,
                           const StyleAnimationEntry *entry,
                           const AnimationItem *item,
                           StyleAnimationEventType type, double elapsed,
                           double when)
{
    StyleAnimationEvent event = {
        .type = type, .node = entry->node,
        .pseudo = (PseudoElement) entry->pseudo, .name = item->name,
        .elapsed = elapsed / 1000.0, .when = when
    };
    return service->event(service->context, &event);
}

/* Tells of the animations of a dead entry that stopped before their end.
   False while some are left to tell of. */
static bool animation_cancel(const StyleAnimationService *service,
                             StyleAnimationEntry *entry)
{
    for (size_t i = 0; i < entry->item_count; i++) {
        AnimationItem *item = &entry->items[i];
        if (entry->node != NULL && animation_item_running(item)) {
            if (!service->deliver) return false;
            double time = (item->flags & ANIMATION_HELD) != 0
                ? item->hold : service->now - item->start;
            /* One that is over before its start was told is not told. */
            if ((item->flags & ANIMATION_STARTED) != 0 || time < item->delay)
                (void) animation_send(service, entry, item,
                                      STYLE_ANIMATION_EVENT_CANCEL,
                                      fmax(0.0, time - item->delay), -1.0);
        }
        item->flags = 0;
    }
    return true;
}

/* The element has no box: its animations begin anew when it gets one. A
   dead copy of them tells of those that were running. */
static void animation_rewind(StyleAnimations *animations,
                             StyleAnimationEntry *entry)
{
    bool running = false;
    for (size_t i = 0; i < entry->item_count; i++)
        running |= animation_item_running(&entry->items[i]);
    AnimationItem *items = running
        ? budget_malloc(animations->budget, entry->items_size) : NULL;
    StyleAnimationEntry *stopped = items == NULL ? NULL : animation_append(
        animations, entry->node, (PseudoElement) entry->pseudo, true);
    if (stopped == NULL) {
        budget_free(animations->budget, items);
    } else {
        memcpy(items, entry->items, entry->items_size);
        for (size_t i = 0; i < entry->item_count; i++)
            items[i].name = (char *) items
                + (entry->items[i].name - (char *) entry->items);
        stopped->items = items;
        stopped->item_count = entry->item_count;
        stopped->items_size = entry->items_size;
    }
    for (size_t i = 0; i < entry->item_count; i++)
        animation_item_reset(animations, &entry->items[i]);
}

/* Moves one item to `now`: its phase, and the events now due. Lowers
   *wait to when it next has something to do. */
static bool animation_item_advance(const StyleAnimationService *service,
                                   StyleAnimationEntry *entry,
                                   AnimationItem *item, double lead,
                                   double *wait)
{
    if (item->timeline != ANIMATION_TIME || item->name[0] == '\0')
        return false;
    if ((item->flags & ANIMATION_CLOCKED) == 0) {
        item->start = service->now;
        item->flags |= ANIMATION_CLOCKED;
    }
    bool paused = (item->flags & ANIMATION_PAUSED) != 0;
    if (paused && (item->flags & ANIMATION_HELD) == 0) {
        item->hold = service->now - item->start;
        item->flags |= ANIMATION_HELD;
    } else if (!paused && (item->flags & ANIMATION_HELD) != 0) {
        item->start = service->now - item->hold;
        item->flags &= (uint8_t) ~ANIMATION_HELD;
    }
    double time = paused ? item->hold : service->now - item->start;
    double span = animation_span(item);
    double end = item->delay + span;
    uint8_t phase = animation_phase_at(item, paused ? time : time + lead);
    /* What was shown early stays shown. */
    bool moved = phase > item->phase;
    if (moved) item->phase = phase;
    double due = INFINITY;
    if ((item->flags & ANIMATION_STARTED) == 0) {
        if (time < item->delay) {
            due = item->delay - time;
        } else if (service->deliver) {
            double from = fmin(fmax(-item->delay, 0.0), span);
            if (animation_send(service, entry, item,
                               STYLE_ANIMATION_EVENT_START, from,
                               item->start + fmax(item->delay, 0.0)))
                item->flags |= ANIMATION_STARTED;
            if (item->duration > 0.0)
                item->reported = floor(from / item->duration);
        } else {
            due = 0.0;
        }
    }
    if (due == INFINITY && (item->flags & ANIMATION_ENDED) == 0) {
        if (time >= end) {
            if (!service->deliver) due = 0.0;
            else if (animation_send(service, entry, item,
                                    STYLE_ANIMATION_EVENT_END, span,
                                    item->start + end))
                item->flags |= ANIMATION_ENDED;
        } else if (item->duration > 0.0) {
            due = end - time;
            double turn = floor((time - item->delay) / item->duration);
            if (service->iterations || item->iterations > 0.0) {
                if (turn > item->reported) {
                    if (service->deliver) {
                        (void) animation_send(
                            service, entry, item,
                            STYLE_ANIMATION_EVENT_ITERATION,
                            turn * item->duration,
                            item->start + item->delay
                                + turn * item->duration);
                        item->reported = turn;
                    } else {
                        due = 0.0;
                    }
                }
                due = fmin(due, (turn + 1.0) * item->duration
                                    + item->delay - time);
            }
        }
    }
    if (paused && due > 0.0) due = INFINITY;
    if (due < *wait) *wait = due;
    return moved;
}

double style_animations_service(StyleAnimations *animations,
                                const Stylesheet *sheet,
                                const StyleAnimationService *service)
{
    double wait = INFINITY;
    if (animations == NULL || animations->busy) return -1.0;
    animations->busy = true;
    animations->now = service->now;
    double lead = 0.0;
    for (StyleAnimationEntry *entry = animations->first; entry != NULL;
         entry = entry->next) {
        if (!entry->dead && (!sheet->has_motion_keyframes
                             || !animation_node_connected(entry->node))) {
            bool inside = animation_node_connected(entry->node);
            animation_kill(animations, entry);
            if (!inside) entry->node = NULL;
        }
        if (entry->dead) {
            if (!animation_cancel(service, entry)) wait = 0.0;
            continue;
        }
        if (entry->rendered_generation != service->generation) {
            entry->rendered = service->rendered(service->context, entry->node);
            entry->rendered_generation = service->generation;
        }
        bool rendered = entry->rendered;
        /* Asking resolves styles, which can end this animation. */
        if (entry->dead) {
            wait = 0.0;
            continue;
        }
        bool moved = false;
        if (!rendered) {
            for (size_t i = 0; i < entry->item_count; i++)
                moved |= (entry->items[i].flags & ANIMATION_CLOCKED) != 0;
            if (!moved) continue;
            animation_rewind(animations, entry);
        } else {
            for (size_t i = 0; i < entry->item_count; i++)
                moved |= animation_item_advance(service, entry,
                                                &entry->items[i], lead,
                                                &wait);
        }
        if (!moved || animation_compose(animations, sheet, entry, false))
            continue;
        lead = ANIMATION_COALESCE_MS;
        service->changed(service->context, entry->node,
                         (PseudoElement) entry->pseudo, entry->text,
                         entry->text_length);
        (void) animation_compose(animations, sheet, entry, true);
        service->changed(service->context, entry->node,
                         (PseudoElement) entry->pseudo, entry->text,
                         entry->text_length);
    }
    animations->busy = false;
    StyleAnimationEntry **link = &animations->first;
    animations->last = NULL;
    while (*link != NULL) {
        StyleAnimationEntry *entry = *link;
        bool waiting = false;
        for (size_t i = 0; entry->node != NULL && i < entry->item_count; i++)
            waiting |= entry->items[i].flags != 0;
        if (entry->dead && !waiting) {
            *link = entry->next;
            animation_entry_free(animations, entry);
        } else {
            animations->last = entry;
            link = &entry->next;
        }
    }
    return wait == INFINITY ? -1.0 : wait;
}

/* ---- getComputedStyle ---- */

static void animation_print(char *output, size_t size, size_t *used,
                            const char *text)
{
    size_t length = strlen(text);
    if (*used < size && length < size - *used)
        memcpy(output + *used, text, length + 1u);
    *used += length;
}

__attribute__((noinline))
static void animation_print_component(StyleTransitionKind kind,
                                      const AnimationParts *parts,
                                      const char *item, size_t item_length,
                                      char *output, size_t size, size_t *used)
{
    char number[40];
    const char *text = number;
    switch (kind) {
    case STYLE_ANIMATION_NAME: {
        /* Unquoted, these names would be no name. */
        const char *quote = parts->name_quoted
            && (span_case_equal(parts->name, parts->name_length, "none")
                || transition_value_is_css_wide(parts->name,
                                                parts->name_length))
            ? "\"" : "";
        animation_print(output, size, used, quote);
        for (size_t i = 0; i < parts->name_length; i++) {
            char one[2] = {parts->name[i], '\0'};
            animation_print(output, size, used, one);
        }
        animation_print(output, size, used, quote);
        return;
    }
    case STYLE_ANIMATION_DURATION:
    case STYLE_ANIMATION_DELAY:
        snprintf(number, sizeof(number), "%gs",
                 (kind == STYLE_ANIMATION_DELAY ? parts->delay
                                                : parts->duration) / 1000.0);
        break;
    case STYLE_ANIMATION_TIMING: {
        char timing[STYLE_TIMING_FUNCTION_CAPACITY] = "ease";
        if (parts->timing != NULL)
            (void) style_timing_function(parts->timing, parts->timing_length,
                                         timing, sizeof(timing));
        animation_print(output, size, used, timing);
        return;
    }
    case STYLE_ANIMATION_ITERATIONS:
        if (parts->iterations < 0.0) text = "infinite";
        else snprintf(number, sizeof(number), "%g", parts->iterations);
        break;
    case STYLE_ANIMATION_DIRECTION:
        text = animation_directions[parts->direction];
        break;
    case STYLE_ANIMATION_FILL: text = animation_fills[parts->fill]; break;
    case STYLE_ANIMATION_PLAY_STATE:
        text = parts->paused ? "paused" : "running";
        break;
    default:
        if (parts->timeline == ANIMATION_TIME) text = "auto";
        else if (parts->timeline == ANIMATION_NO_TIMELINE) text = "none";
        else {
            const char *tl = parts->timeline_text != NULL
                ? parts->timeline_text : item;
            size_t tl_length = parts->timeline_text != NULL
                ? parts->timeline_length : item_length;
            for (size_t i = 0; i < tl_length; i++) {
                char one[2] = {tl[i], '\0'};
                animation_print(output, size, used, one);
            }
            return;
        }
        break;
    }
    animation_print(output, size, used, text);
}

size_t style_animation_value(const Stylesheet *sheet, lxb_dom_node_t *node,
                           PseudoElement pseudo, StyleTransitionKind kind,
                           char *output, size_t size)
{
    /* The order the shorthand is written in. */
    static const uint8_t written[] = {
        STYLE_ANIMATION_DURATION, STYLE_ANIMATION_TIMING,
        STYLE_ANIMATION_DELAY, STYLE_ANIMATION_ITERATIONS,
        STYLE_ANIMATION_DIRECTION, STYLE_ANIMATION_FILL,
        STYLE_ANIMATION_PLAY_STATE, STYLE_ANIMATION_NAME
    };
    const StyleTransitionRule *winners[STYLE_ANIMATION_LONGHANDS] = {NULL};
    StyleTransitionRule inline_rules[STYLE_ANIMATION_LONGHANDS + 1u] = {{0}};
    output[0] = '\0';
    style_motion_winners(sheet, node, pseudo, STYLE_ANIMATION_SHORTHAND,
                         STYLE_ANIMATION_LONGHANDS, winners, inline_rules);
    bool shorthand = kind == STYLE_ANIMATION_SHORTHAND;
    const StyleTransitionRule *timeline =
        winners[STYLE_ANIMATION_TIMELINE - STYLE_ANIMATION_NAME];
    /* The shorthand cannot say a timeline. */
    if (shorthand && timeline != NULL
        && timeline->kind == STYLE_ANIMATION_TIMELINE
        && !span_case_equal(timeline->value, timeline->value_length, "auto")
        && !transition_value_is_css_wide(timeline->value,
                                         timeline->value_length)) return 0;
    size_t used = 0, items = 1;
    for (size_t i = 0; i < items; i++) {
        if (i != 0) animation_print(output, size, &used, ", ");
        size_t start = used;
        bool timed = false;
        for (unsigned k = 0; k < (shorthand ? sizeof(written) : 1u); k++) {
            StyleTransitionKind part = shorthand
                ? (StyleTransitionKind) written[k] : kind;
            const StyleTransitionRule *rule =
                winners[part - STYLE_ANIMATION_NAME];
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
            size_t length = 0;
            const char *value = style_motion_rule_value(
                sheet, node, pseudo, rule, resolved, &length);
            AnimationParts parts = animation_initial;
            if (value != NULL
                && style_animation_value_valid(
                       (StyleTransitionKind) rule->kind, value, length)) {
                (void) animation_item_at((StyleTransitionKind) rule->kind,
                                         value, length, i, &parts);
                size_t count = animation_list_count(value, length);
                if (part == (shorthand ? STYLE_ANIMATION_NAME : kind)
                    && (part != STYLE_ANIMATION_TIMELINE
                        || rule->kind == STYLE_ANIMATION_TIMELINE)
                    && count > items) items = count;
            }
            /* The shorthand leaves out what is initial. */
            if (shorthand
                && (part == STYLE_ANIMATION_DURATION
                        ? parts.duration == 0.0
                    : part == STYLE_ANIMATION_TIMING
                        ? parts.timing == NULL
                          || span_case_equal(parts.timing,
                                             parts.timing_length, "ease")
                    : part == STYLE_ANIMATION_DELAY ? parts.delay == 0.0
                    : part == STYLE_ANIMATION_ITERATIONS
                        ? parts.iterations == 1.0
                    : part == STYLE_ANIMATION_DIRECTION
                        ? parts.direction == 0
                    : part == STYLE_ANIMATION_FILL ? parts.fill == 0
                    : part == STYLE_ANIMATION_PLAY_STATE ? !parts.paused
                    : (!parts.name_quoted
                       && span_case_equal(parts.name, parts.name_length,
                                          "none"))))
                continue;
            if (used != start) animation_print(output, size, &used, " ");
            /* A lone time would read as the duration. */
            timed |= part == STYLE_ANIMATION_DURATION;
            if (shorthand && part == STYLE_ANIMATION_DELAY && !timed)
                animation_print(output, size, &used, "0s ");
            animation_print_component(part, &parts, value, length, output,
                                      size, &used);
        }
        if (used == start) animation_print(output, size, &used, "none");
    }
    return used;
}
