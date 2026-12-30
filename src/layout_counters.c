/* Generated text: content lists with attr(), counters and quotes, the CSS
   counters they print, and the counter styles that write a number, for list
   markers too. */

#include "fnv1a.h"
#include "layout_internal.h"
#include "tilefinch/platform.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---- Text the layout keeps ---- */

typedef struct LayoutTextChunk {
    struct LayoutTextChunk *next;
    size_t used, capacity;
    max_align_t data[];
} LayoutTextChunk;

typedef struct LayoutKeptText {
    struct LayoutKeptText *next;
    size_t length;
    char text[];
} LayoutKeptText;

struct LayoutGeneratedTexts {
    LayoutTextChunk *chunks;
    size_t bytes;
    LayoutKeptText *heads[64];
};

void layout_generated_texts_release(LayoutDocument *layout)
{
    struct LayoutGeneratedTexts *texts = layout->generated_texts;
    if (texts == NULL) return;
    while (texts->chunks != NULL) {
        LayoutTextChunk *next = texts->chunks->next;
        budget_free(layout->budget, texts->chunks);
        texts->chunks = next;
    }
    budget_free(layout->budget, texts);
    layout->generated_texts = NULL;
}

bool layout_owns_text(const LayoutDocument *layout, const char *text)
{
    if (layout->generated_texts == NULL) return false;
    uintptr_t at = (uintptr_t) text;
    for (const LayoutTextChunk *chunk = layout->generated_texts->chunks;
         chunk != NULL; chunk = chunk->next) {
        uintptr_t start = (uintptr_t) chunk->data;
        if (at >= start && at - start < chunk->used) return true;
    }
    return false;
}

/* One copy of each text, which a layout attempt that is taken back leaves
   for the next one: repeated bullets and numbers dominate real lists. */
const char *layout_retain_generated_text(
    LayoutDocument *layout, const char *text, size_t length)
{
    if (layout == NULL || layout->budget == NULL || text == NULL
        || length == 0 || length > LAYOUT_GENERATED_TEXT_LIMIT) return NULL;
    struct LayoutGeneratedTexts *texts = layout->generated_texts;
    if (texts == NULL) {
        texts = budget_calloc(layout->budget, 1, sizeof(*texts));
        if (texts == NULL) return NULL;
        layout->generated_texts = texts;
    }
    LayoutKeptText **head = &texts->heads[
        style_fnv1a(STYLE_FNV1A_SEED, text, length, false)
        % (sizeof(texts->heads) / sizeof(texts->heads[0]))];
    for (LayoutKeptText *kept = *head; kept != NULL; kept = kept->next)
        if (kept->length == length && memcmp(kept->text, text, length) == 0)
            return kept->text;
    const size_t align = sizeof(max_align_t);
    size_t need = (sizeof(LayoutKeptText) + length + align) / align * align;
    LayoutTextChunk *chunk = texts->chunks;
    if (chunk == NULL || chunk->capacity - chunk->used < need) {
        size_t capacity = chunk == NULL ? 512u
            : chunk->capacity < 8192u ? chunk->capacity * 2u : 16384u;
        if (capacity < need) capacity = need;
        if (texts->bytes > LAYOUT_GENERATED_TEXT_LIMIT) return NULL;
        chunk = budget_malloc(layout->budget, sizeof(*chunk) + capacity);
        if (chunk == NULL) return NULL;
        chunk->next = texts->chunks;
        chunk->used = 0;
        chunk->capacity = capacity;
        texts->chunks = chunk;
        texts->bytes += capacity;
    }
    LayoutKeptText *kept = (LayoutKeptText *) (void *)
        ((char *) chunk->data + chunk->used);
    chunk->used += need;
    kept->next = *head;
    kept->length = length;
    memcpy(kept->text, text, length);
    kept->text[length] = '\0';
    *head = kept;
    return kept->text;
}

/* ---- Text in the making ---- */

/* What is written collects in one buffer of the build. */
typedef struct {
    LayoutContext *context;
    size_t length;
} GeneratedText;

/* Room for `more` bytes and a NUL, or NULL. */
static char *generated_text_room(GeneratedText *out, size_t more)
{
    LayoutContext *context = out->context;
    if (out->length >= STYLE_GENERATED_TEXT_LENGTH_LIMIT
        || more > STYLE_GENERATED_TEXT_LENGTH_LIMIT * 2u) return NULL;
    size_t need = out->length + more + 1u;
    if (need > context->generated_scratch_capacity) {
        size_t capacity = 128u;
        while (capacity < need) capacity *= 2u;
        char *text = budget_realloc(context->layout->budget,
                                    context->generated_scratch, capacity);
        if (text == NULL) return NULL;
        context->generated_scratch = text;
        context->generated_scratch_capacity = capacity;
    }
    return context->generated_scratch + out->length;
}

static void generated_text_add(GeneratedText *out, const char *text,
                               size_t length)
{
    length = style_generated_text_fit(text, length);
    char *at = generated_text_room(out, length);
    if (at == NULL) return;
    memcpy(at, text, length);
    out->length += length;
}

/* Adds what a quoted string in a style sheet spells. */
static void generated_text_add_string(GeneratedText *out, const char *text,
                                      size_t length)
{
    char *at = generated_text_room(out, length * 2u);
    if (at != NULL)
        out->length += style_decode_generated_text(text, at,
                                                   length * 2u + 1u);
}

/* The text so far, kept for the life of the layout. */
static const char *generated_text_keep(GeneratedText *out)
{
    LayoutContext *context = out->context;
    if (out->length == 0) return NULL;
    out->length = style_generated_text_fit(context->generated_scratch,
                                           out->length);
    return layout_retain_generated_text(
        context->layout, context->generated_scratch, out->length);
}

/* ---- Counters ---- */

/* The counters of one name in scope at a place in the document, the
   outermost first. One stands until the box that made it ends or, when there
   is no other around it, until that box's parent does: `levels` holds the
   depth of the box. Several such places are kept, one for each name in use,
   since a heading may print several. */
typedef struct LayoutCounterCursor {
    const char *name;
    size_t next; /* entries counted so far */
    unsigned count;
    uint32_t stamp;
    int values[LAYOUT_COUNTER_DEPTH + 1u];
    uint8_t levels[LAYOUT_COUNTER_DEPTH + 1u];
} LayoutCounterCursor;

#define LAYOUT_COUNTER_CURSORS 4u
/* In LayoutCounterEntry.kind beside the pseudo-element. */
#define COUNTER_ENTRY_LIST_ITEM 0x80u

static int counter_clamp(int64_t value)
{
    return value > INT_MAX ? INT_MAX : value < INT_MIN ? INT_MIN
        : (int) value;
}

/* What a counter property of the text `list` does to `name`: the sum of its
   values or the last one. False when it does not name it. */
static bool counter_named(const char *list, const char *name, bool sum,
                          int *value)
{
    size_t length = strlen(name);
    bool found = false;
    int64_t total = 0;
    for (const char *at = list; at != NULL && *at != '\0';) {
        const char *number = at + strcspn(at, " ");
        bool named = (size_t) (number - at) == length
            && memcmp(at, name, length) == 0;
        char *end = NULL;
        long amount = strtol(number, &end, 10);
        if (end == number) break;
        if (named) {
            total = sum ? total + amount : amount;
            found = true;
        }
        at = end + (*end == ' ');
    }
    if (found) *value = counter_clamp(total);
    return found;
}

/* Gives the box at `level` a counter of its own, in place of one that it or
   a box before it beside it made. */
static void counter_put(LayoutCounterCursor *cursor, unsigned level,
                        int value)
{
    if (cursor->count == 0 || cursor->levels[cursor->count - 1u] != level)
        cursor->levels[cursor->count++] = (uint8_t) level;
    cursor->values[cursor->count - 1u] = value;
}

/* Takes one box of the document into the counters of the cursor's name. */
static void counter_step(LayoutContext *context, LayoutCounterCursor *cursor,
                         const LayoutCounterEntry *entry, bool list_items)
{
    const Stylesheet *sheet = context->sheet;
    unsigned level = entry->depth;
    while (cursor->count != 0
           && (cursor->levels[cursor->count - 1u] > level
               || (cursor->count > 1u
                   && cursor->levels[cursor->count - 1u] == level)))
        cursor->count--;
    if (entry->marks_id == 0 && !list_items) return;
    int value = 0;
    if (counter_named(style_mark(sheet, entry->marks_id,
                                 STYLE_MARK_COUNTER_RESET),
                      cursor->name, false, &value)) {
        counter_put(cursor, level, value);
    } else if (list_items && entry->kind == PSEUDO_NONE
               && layout_node_is_list(entry->node)) {
        counter_put(cursor, level, 0);
    }
    bool increments = counter_named(
        style_mark(sheet, entry->marks_id, STYLE_MARK_COUNTER_INCREMENT),
        cursor->name, true, &value);
    if (increments
        || (list_items && (entry->kind & COUNTER_ENTRY_LIST_ITEM) != 0)) {
        if (cursor->count == 0) counter_put(cursor, level, 0);
        int *top = &cursor->values[cursor->count - 1u];
        *top = increments ? counter_clamp((int64_t) *top + value)
            : document_node_is_tag(entry->node, LXB_TAG_LI)
              && layout_node_is_list(entry->node->parent)
            ? layout_list_item_ordinal(context, entry->node)
            : counter_clamp((int64_t) *top + 1);
    }
    if (counter_named(style_mark(sheet, entry->marks_id,
                                 STYLE_MARK_COUNTER_SET),
                      cursor->name, false, &value)) {
        if (cursor->count == 0) counter_put(cursor, level, 0);
        cursor->values[cursor->count - 1u] = value;
    }
}

static bool counter_index_add(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style, unsigned depth,
                              unsigned kind)
{
    if (context->counter_entry_count == context->counter_entry_capacity) {
        size_t capacity = context->counter_entry_capacity;
        size_t next = capacity > LAYOUT_COUNTER_NODE_LIMIT / 2u
            ? LAYOUT_COUNTER_NODE_LIMIT : capacity * 2u;
        LayoutCounterEntry *grown = next > capacity
            ? budget_realloc(context->layout->budget, context->counter_entries,
                             next * sizeof(*grown)) : NULL;
        if (grown == NULL) {
            context->counter_entries_allocation_failed |= next > capacity;
            context->counter_entries_bounded_out = true;
            return false;
        }
        context->counter_entries = grown;
        context->counter_entry_capacity = next;
    }
    context->counter_entries[context->counter_entry_count++] =
        (LayoutCounterEntry) {
            .node = node, .marks_id = style->marks_id,
            .depth = (uint8_t) depth, .kind = (uint8_t) kind
        };
    return true;
}

/* An entry for a pseudo-element with a box that counts. */
static __attribute__((noinline)) bool counter_index_pseudo(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    unsigned depth, PseudoElement pseudo)
{
    ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                                  parent);
    return !style.generated_content || style.display == DISPLAY_NONE
        || style.marks_id == 0
        || counter_index_add(context, node, &style, depth, pseudo);
}

/* Files every element with a box, in document order. The styles of the
   elements around the current one stand in memory that grows with the
   depth. `root` is the document. */
static void counter_index_build(LayoutContext *context, lxb_dom_node_t *root)
{
    Budget *budget = context->layout->budget;
    bool pseudos = style_pseudo_counts(context->sheet);
    /* The style cache is keyed by node alone. A slotted element's style here
       comes from its host, but in layout from its slot: below this depth the
       two are kept apart. */
    unsigned uncached_depth = UINT_MAX;
    ComputedStyle initial_root = layout_initial_root_style();
    ComputedStyle *styles = NULL;
    unsigned depth = 0, capacity = 0;
    lxb_dom_node_t *node = root->first_child;
    while (node != NULL) {
        /* Whether the element has a box and may hold more. */
        bool open = false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && depth < LAYOUT_COUNTER_DEPTH) {
            if (!layout_cooperate(context, node)) break;
            if (depth == capacity) {
                ComputedStyle *grown = budget_realloc(
                    budget, styles, (capacity + 16u) * sizeof(*styles));
                if (grown == NULL) {
                    context->counter_entries_allocation_failed = true;
                    context->counter_entries_bounded_out = true;
                    break;
                }
                styles = grown;
                capacity += 16u;
            }
            ComputedStyle *style = &styles[depth];
            if (depth <= uncached_depth)
                uncached_depth = depth != 0 && styles[depth - 1u].shadow_host
                        && !document_node_is_shadow_carrier(node)
                    ? depth : UINT_MAX;
            if (uncached_depth == UINT_MAX)
                layout_style_for_node_into(
                    context, node, depth == 0 ? &initial_root : style - 1,
                    style);
            else
                *style = style_for_node(context->sheet, node, style - 1);
            /* display:none creates no counters, nor does what is in it. */
            open = style->display != DISPLAY_NONE;
            if (open
                && (!counter_index_add(context, node, style, depth,
                        PSEUDO_NONE
                            | (style->list_item ? COUNTER_ENTRY_LIST_ITEM : 0))
                    || (pseudos && !counter_index_pseudo(
                            context, node, style, depth + 1u,
                            PSEUDO_BEFORE)))) break;
        }
        if (open && node->first_child != NULL) {
            node = node->first_child;
            depth++;
            continue;
        }
        for (;;) {
            if (open && pseudos
                && !counter_index_pseudo(context, node, &styles[depth],
                                         depth + 1u, PSEUDO_AFTER)) {
                node = NULL;
                break;
            }
            if (depth == 0 || node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            depth--;
            open = true;
        }
    }
    budget_free(budget, styles);
}

static void counter_index_prepare(LayoutContext *context)
{
    const Stylesheet *sheet = context->sheet;
    context->counter_entries_prepared = true;
    lxb_dom_node_t *root = lxb_dom_interface_node(context->document->html);
    LayoutReuseCache *reuse = context->reuse;
    if (reuse != NULL && reuse->counter_entries != NULL
        && reuse->counter_root == root
        && !stylesheet_has_container_queries(sheet)) {
        context->counter_entries = reuse->counter_entries;
        context->counter_entry_count = reuse->counter_count;
        context->counter_entry_capacity = reuse->counter_capacity;
        context->counter_entries_bounded_out = reuse->counter_bounded_out;
        reuse->stats.retained_bytes -= reuse->counter_capacity
            * sizeof(*reuse->counter_entries);
        reuse->counter_entries = NULL;
        reuse->counter_root = NULL;
        reuse->counter_count = reuse->counter_capacity = 0;
        reuse->counter_bounded_out = false;
        reuse->stats.counter_index_hits++;
    }
    if (context->counter_entries == NULL) {
        /* Parse-time count is only a starting estimate: script mutations and
           pseudo-elements grow the index. */
        size_t count = context->document->element_count;
        count = count < LAYOUT_COUNTER_NODE_LIMIT
            ? count + 1u : LAYOUT_COUNTER_NODE_LIMIT;
        if (reuse != NULL) reuse->stats.counter_index_builds++;
        context->counter_entries = budget_malloc(
            context->layout->budget, count * sizeof(LayoutCounterEntry));
        if (context->counter_entries != NULL) {
            context->counter_entry_capacity = count;
            /* Replay the page's exact matched-rule lists as layout itself
               does, so a relayout does not match every element again. */
            StyleRetainedMatches *previous_matches =
                style_retained_matches_attach(
                    sheet, reuse != NULL && reuse->sheet == sheet
                               ? reuse->matches : NULL);
            tilefinch_platform_trace_step("layout-counter-index");
            counter_index_build(context, root);
            (void) style_retained_matches_attach(sheet, previous_matches);
            tilefinch_platform_trace_step("layout-counter-done");
        }
    }
    /* A refusal degrades the generated numbers to zero, once, rather than
       retrying an expensive tree walk per label. */
    if (context->counter_entries != NULL) {
        context->counter_cursors = budget_calloc(
            context->layout->budget, LAYOUT_COUNTER_CURSORS,
            sizeof(*context->counter_cursors));
    }
}

/* The last entry that counts for a pseudo-element of `node`: what comes
   before ::after includes all the element holds. The search starts at the
   last label, so labels in document order scan the index once. */
static size_t counter_target(LayoutContext *context,
                             const lxb_dom_node_t *node, PseudoElement pseudo)
{
    const LayoutCounterEntry *entries = context->counter_entries;
    size_t count = context->counter_entry_count, visits = 0;
    size_t target = context->counter_lookup < count
        ? context->counter_lookup : 0;
    while (visits < count
           && (entries[target].node != node
               || (entries[target].kind & ~COUNTER_ENTRY_LIST_ITEM)
                   != PSEUDO_NONE)) {
        target = target + 1u < count ? target + 1u : 0;
        visits++;
    }
    bool found = visits < count;
    visits += found;
    if (found) {
        context->counter_lookup = target;
        unsigned depth = entries[target].depth;
        if (pseudo == PSEUDO_AFTER) {
            while (target + 1u < count && entries[target + 1u].depth > depth) {
                target++;
                visits++;
            }
        } else if (pseudo == PSEUDO_BEFORE && target + 1u < count
                   && entries[target + 1u].node == node) {
            target += entries[target + 1u].kind == PSEUDO_BEFORE;
        }
    }
    if (context->reuse != NULL)
        context->reuse->stats.counter_lookup_visits += visits;
    return found ? target : SIZE_MAX;
}

/* The counters named `name`, a text the layout keeps, at a pseudo-element
   of `node`; NULL when none can be told. */
static const LayoutCounterCursor *layout_counters(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name)
{
    context->counter_reads++;
    if (context->cancelled || context->sheet == NULL || node == NULL
        || name == NULL) return NULL;
    if (!context->counter_entries_prepared) counter_index_prepare(context);
    size_t target = context->counter_cursors == NULL ? SIZE_MAX
        : counter_target(context, node, pseudo);
    if (target == SIZE_MAX) return NULL;
    LayoutCounterCursor *cursor = &context->counter_cursors[0];
    for (unsigned i = 0; i < LAYOUT_COUNTER_CURSORS; i++) {
        LayoutCounterCursor *at = &context->counter_cursors[i];
        if (at->name == name) {
            cursor = at;
            break;
        }
        if (at->stamp < cursor->stamp) cursor = at;
    }
    if (cursor->name != name || cursor->next > target + 1u) {
        cursor->name = name;
        cursor->next = 0;
        cursor->count = 0;
    }
    cursor->stamp = context->counter_reads;
    bool list_items = strcmp(name, "list-item") == 0;
    for (; cursor->next <= target; cursor->next++) {
        const LayoutCounterEntry *entry =
            &context->counter_entries[cursor->next];
        if (!layout_cooperate(context, entry->node)) return NULL;
        counter_step(context, cursor, entry, list_items);
    }
    return cursor;
}

/* ---- Counter styles ---- */

/* Written as @counter-style rules are; without a system they are numeric.
   "cjk" stands for the longhand styles of East Asia, whose digits are
   followed by the ten, hundred and thousand: 1 leaves a one out before the
   ten of 10 to 19, 2 before every unit, and 2 and 4 write no zero between
   digits. */
static const char *const counter_styles[] = {
    "lower-alpha{system:alphabetic;symbols:"
    "a b c d e f g h i j k l m n o p q r s t u v w x y z",
    "upper-alpha{system:alphabetic;symbols:"
    "A B C D E F G H I J K L M N O P Q R S T U V W X Y Z",
    "lower-latin{system:extends lower-alpha",
    "upper-latin{system:extends upper-alpha",
    "lower-roman{system:additive;range:1 3999;additive-symbols:"
    "1000 m,900 cm,500 d,400 cd,100 c,90 xc,50 l,40 xl,10 x,9 ix,5 v,4 iv,1 i",
    "upper-roman{system:additive;range:1 3999;additive-symbols:"
    "1000 M,900 CM,500 D,400 CD,100 C,90 XC,50 L,40 XL,10 X,9 IX,5 V,4 IV,1 I",
    "decimal-leading-zero{pad:2 '0'",
    "disc{system:cyclic;symbols:\xe2\x80\xa2;suffix:' '",
    "circle{system:cyclic;symbols:\xe2\x97\xa6;suffix:' '",
    "square{system:cyclic;symbols:\xe2\x96\xaa;suffix:' '",
    "disclosure-closed{system:cyclic;symbols:\xe2\x96\xba;suffix:' '",
    "disclosure-open{system:cyclic;symbols:\xe2\x96\xbc;suffix:' '",
    "lower-greek{system:alphabetic;symbols:"
    "α β γ δ ε ζ η θ ι κ λ μ ν ξ ο π ρ σ τ υ φ χ ψ ω",
    "arabic-indic{symbols:٠ ١ ٢ ٣ ٤ ٥ ٦ ٧ ٨ ٩",
    "persian{symbols:۰ ۱ ۲ ۳ ۴ ۵ ۶ ۷ ۸ ۹",
    "urdu{system:extends persian",
    "devanagari{symbols:० १ २ ३ ४ ५ ६ ७ ८ ९",
    "bengali{symbols:০ ১ ২ ৩ ৪ ৫ ৬ ৭ ৮ ৯",
    "gurmukhi{symbols:੦ ੧ ੨ ੩ ੪ ੫ ੬ ੭ ੮ ੯",
    "gujarati{symbols:૦ ૧ ૨ ૩ ૪ ૫ ૬ ૭ ૮ ૯",
    "oriya{symbols:୦ ୧ ୨ ୩ ୪ ୫ ୬ ୭ ୮ ୯",
    "tamil{symbols:௦ ௧ ௨ ௩ ௪ ௫ ௬ ௭ ௮ ௯",
    "telugu{symbols:౦ ౧ ౨ ౩ ౪ ౫ ౬ ౭ ౮ ౯",
    "kannada{symbols:೦ ೧ ೨ ೩ ೪ ೫ ೬ ೭ ೮ ೯",
    "malayalam{symbols:൦ ൧ ൨ ൩ ൪ ൫ ൬ ൭ ൮ ൯",
    "thai{symbols:๐ ๑ ๒ ๓ ๔ ๕ ๖ ๗ ๘ ๙",
    "lao{symbols:໐ ໑ ໒ ໓ ໔ ໕ ໖ ໗ ໘ ໙",
    "tibetan{symbols:༠ ༡ ༢ ༣ ༤ ༥ ༦ ༧ ༨ ༩",
    "myanmar{symbols:၀ ၁ ၂ ၃ ၄ ၅ ၆ ၇ ၈ ၉",
    "khmer{symbols:០ ១ ២ ៣ ៤ ៥ ៦ ៧ ៨ ៩",
    "cambodian{system:extends khmer",
    "mongolian{symbols:᠐ ᠑ ᠒ ᠓ ᠔ ᠕ ᠖ ᠗ ᠘ ᠙",
    "cjk-decimal{symbols:〇 一 二 三 四 五 六 七 八 九;suffix:、",
    "cjk-earthly-branch{system:alphabetic;suffix:、;symbols:"
    "子 丑 寅 卯 辰 巳 午 未 申 酉 戌 亥",
    "cjk-heavenly-stem{system:alphabetic;suffix:、;symbols:"
    "甲 乙 丙 丁 戊 己 庚 辛 壬 癸",
    "cjk-ideographic{system:extends trad-chinese-informal",
    "trad-chinese-informal{system:cjk 1;suffix:、;negative:負;symbols:"
    "零 一 二 三 四 五 六 七 八 九 十 百 千",
    "trad-chinese-formal{system:cjk 0;suffix:、;negative:負;symbols:"
    "零 壹 貳 參 肆 伍 陸 柒 捌 玖 拾 佰 仟",
    "simp-chinese-informal{system:cjk 1;suffix:、;negative:负;symbols:"
    "零 一 二 三 四 五 六 七 八 九 十 百 千",
    "simp-chinese-formal{system:cjk 0;suffix:、;negative:负;symbols:"
    "零 壹 贰 叁 肆 伍 陆 柒 捌 玖 拾 佰 仟",
    "japanese-informal{system:cjk 2;suffix:、;negative:マイナス;symbols:"
    "〇 一 二 三 四 五 六 七 八 九 十 百 千",
    "japanese-formal{system:cjk 4;suffix:、;negative:マイナス;symbols:"
    "零 壱 弐 参 四 伍 六 七 八 九 拾 百 阡",
    "korean-hangul-formal{system:cjk 4;suffix:', ';negative:'마이너스 '"
    ";symbols:영 일 이 삼 사 오 육 칠 팔 구 십 백 천",
    "korean-hanja-informal{system:cjk 2;suffix:', ';negative:'마이너스 '"
    ";symbols:零 一 二 三 四 五 六 七 八 九 十 百 千",
    "korean-hanja-formal{system:cjk 4;suffix:', ';negative:'마이너스 '"
    ";symbols:零 壹 貳 參 四 五 六 七 八 九 拾 百 仟",
    "hiragana{system:alphabetic;suffix:、;symbols:"
    "あ い う え お か き く け こ さ し す せ そ た ち つ て と な に ぬ ね の "
    "は ひ ふ へ ほ ま み む め も や ゆ よ ら り る れ ろ わ ゐ ゑ を ん",
    "katakana{system:alphabetic;suffix:、;symbols:"
    "ア イ ウ エ オ カ キ ク ケ コ サ シ ス セ ソ タ チ ツ テ ト ナ ニ ヌ ネ ノ "
    "ハ ヒ フ ヘ ホ マ ミ ム メ モ ヤ ユ ヨ ラ リ ル レ ロ ワ ヰ ヱ ヲ ン",
    "hiragana-iroha{system:alphabetic;suffix:、;symbols:"
    "い ろ は に ほ へ と ち り ぬ る を わ か よ た れ そ つ ね な ら む う ゐ "
    "の お く や ま け ふ こ え て あ さ き ゆ め み し ゑ ひ も せ す",
    "katakana-iroha{system:alphabetic;suffix:、;symbols:"
    "イ ロ ハ ニ ホ ヘ ト チ リ ヌ ル ヲ ワ カ ヨ タ レ ソ ツ ネ ナ ラ ム ウ ヰ "
    "ノ オ ク ヤ マ ケ フ コ エ テ ア サ キ ユ メ ミ シ ヱ ヒ モ セ ス",
    "hebrew{system:additive;range:1 10999;additive-symbols:"
    "10000 י׳,9000 ט׳,8000 ח׳,7000 ז׳,6000 ו׳,5000 ה׳,4000 ד׳,3000 ג׳,"
    "2000 ב׳,1000 א׳,400 ת,300 ש,200 ר,100 ק,90 צ,80 פ,70 ע,60 ס,50 נ,40 מ,"
    "30 ל,20 כ,19 יט,18 יח,17 יז,16 טז,15 טו,10 י,9 ט,8 ח,7 ז,6 ו,5 ה,4 ד,"
    "3 ג,2 ב,1 א",
    "georgian{system:additive;range:1 19999;additive-symbols:"
    "10000 ჵ,9000 ჰ,8000 ჯ,7000 ჴ,6000 ხ,5000 ჭ,4000 წ,3000 ძ,2000 ც,1000 ჩ,"
    "900 შ,800 ყ,700 ღ,600 ქ,500 ფ,400 ჳ,300 ტ,200 ს,100 რ,90 ჟ,80 პ,70 ო,"
    "60 ჲ,50 ნ,40 მ,30 ლ,20 კ,10 ი,9 თ,8 ჱ,7 ზ,6 ვ,5 ე,4 დ,3 გ,2 ბ,1 ა",
    "armenian{system:additive;range:1 9999;additive-symbols:"
    "9000 Ք,8000 Փ,7000 Ւ,6000 Ց,5000 Ր,4000 Տ,3000 Վ,2000 Ս,1000 Ռ,900 Ջ,"
    "800 Պ,700 Չ,600 Ո,500 Շ,400 Ն,300 Յ,200 Մ,100 Ճ,90 Ղ,80 Ձ,70 Հ,60 Կ,"
    "50 Ծ,40 Խ,30 Լ,20 Ի,10 Ժ,9 Թ,8 Ը,7 Է,6 Զ,5 Ե,4 Դ,3 Գ,2 Բ,1 Ա",
    "upper-armenian{system:extends armenian",
    "lower-armenian{system:additive;range:1 9999;additive-symbols:"
    "9000 ք,8000 փ,7000 ւ,6000 ց,5000 ր,4000 տ,3000 վ,2000 ս,1000 ռ,900 ջ,"
    "800 պ,700 չ,600 ո,500 շ,400 ն,300 յ,200 մ,100 ճ,90 ղ,80 ձ,70 հ,60 կ,"
    "50 ծ,40 խ,30 լ,20 ի,10 ժ,9 թ,8 ը,7 է,6 զ,5 ե,4 դ,3 գ,2 բ,1 ա"
};

typedef struct {
    const char *text;
    size_t length;
} CounterSpan;

/* The descriptors of a counter style: the page's last rule of that name, or
   a built-in one. */
static CounterSpan counter_style_find(const Stylesheet *sheet,
                                      CounterSpan name)
{
    if (sheet != NULL && sheet->has_counter_styles) {
        for (size_t i = sheet->generated_text_count; i != 0; i--) {
            const char *text = sheet->generated_texts[i - 1u];
            if (text[0] != '\1'
                || strncmp(text + 1, name.text, name.length) != 0
                || text[name.length + 1u] != '{') continue;
            text += name.length + 2u;
            return (CounterSpan) {text, strlen(text)};
        }
    }
    for (size_t i = 0; i < sizeof(counter_styles) / sizeof(char *); i++) {
        const char *text = counter_styles[i];
        if (strncasecmp(text, name.text, name.length) != 0
            || text[name.length] != '{') continue;
        text += name.length + 1u;
        return (CounterSpan) {text, strlen(text)};
    }
    return (CounterSpan) {0};
}

static CounterSpan counter_span_trim(CounterSpan span)
{
    while (span.length != 0 && isspace((unsigned char) span.text[0])) {
        span.text++;
        span.length--;
    }
    while (span.length != 0
           && isspace((unsigned char) span.text[span.length - 1u]))
        span.length--;
    return span;
}

static CounterSpan counter_span_after(CounterSpan span, size_t length)
{
    return counter_span_trim(
        (CounterSpan) {span.text + length, span.length - length});
}

static bool counter_span_starts(CounterSpan span, const char *word)
{
    size_t length = strlen(word);
    return span.length >= length
        && strncasecmp(span.text, word, length) == 0;
}

/* The next part of a value up to a `separator` outside quotes, a space
   standing for any white space. */
static bool counter_part(CounterSpan *rest, char separator, CounterSpan *part)
{
    CounterSpan all = counter_span_trim(*rest);
    if (all.length == 0) return false;
    size_t at = 0;
    char quote = 0;
    for (; at < all.length; at++) {
        char c = all.text[at];
        if (c == '\\' && at + 1u < all.length) at++;
        else if (quote != 0) quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'') quote = c;
        else if (separator == ' ' ? isspace((unsigned char) c) != 0
                                  : c == separator) break;
    }
    *part = counter_span_trim((CounterSpan) {all.text, at});
    *rest = counter_span_after(all, at + (at < all.length));
    return true;
}

/* A style's descriptor, its own or that of the style it extends. */
static CounterSpan counter_descriptor(const Stylesheet *sheet,
                                      CounterSpan style, const char *name)
{
    size_t length = strlen(name);
    for (unsigned hop = 0; hop < 8u && style.text != NULL; hop++) {
        CounterSpan rest = style, part, found = {0}, base = {0};
        while (counter_part(&rest, ';', &part)) {
            size_t colon = 0;
            while (colon < part.length && part.text[colon] != ':') colon++;
            if (colon == part.length) continue;
            CounterSpan key = counter_span_trim(
                (CounterSpan) {part.text, colon});
            CounterSpan value = counter_span_after(part, colon + 1u);
            bool named = key.length == length
                && counter_span_starts(key, name);
            if (named) found = value;
            if (key.length != 6u || !counter_span_starts(key, "system"))
                continue;
            base = (CounterSpan) {0};
            if (!counter_span_starts(value, "extends")) continue;
            base = counter_span_after(value, 7u);
            if (named) found = (CounterSpan) {0};
        }
        if (found.text != NULL || base.text == NULL) return found;
        style = counter_style_find(sheet, base);
    }
    return (CounterSpan) {0};
}

/* Adds a symbol: a string or an identifier. */
static void counter_symbol(GeneratedText *out, CounterSpan symbol)
{
    if (symbol.length == 0) return;
    if (symbol.text[0] == '"' || symbol.text[0] == '\'') {
        generated_text_add_string(out, symbol.text, symbol.length);
    } else if (memchr(symbol.text, '\\', symbol.length) == NULL) {
        generated_text_add(out, symbol.text, symbol.length);
    } else if (symbol.length < 32u) {
        char quoted[36];
        snprintf(quoted, sizeof(quoted), "\"%.*s\"", (int) symbol.length,
                 symbol.text);
        generated_text_add_string(out, quoted, symbol.length + 2u);
    }
}

static void counter_symbol_at(GeneratedText *out, CounterSpan symbols,
                              size_t index)
{
    CounterSpan symbol = {0};
    for (size_t i = 0; i <= index; i++)
        if (!counter_part(&symbols, ' ', &symbol)) return;
    counter_symbol(out, symbol);
}

/* An integer at the start of a value, or `otherwise`. */
static long counter_number(CounterSpan value, long otherwise)
{
    char text[16];
    size_t length = value.length < sizeof(text) - 1u
        ? value.length : sizeof(text) - 1u;
    if (length == 0) return otherwise;
    memcpy(text, value.text, length);
    text[length] = '\0';
    char *end = NULL;
    long number = strtol(text, &end, 10);
    return end == text ? otherwise : number;
}

/* No style repeats symbols more often than this for one number. */
#define COUNTER_REPEAT_LIMIT 60u

static void counter_cjk(GeneratedText *out, CounterSpan symbols, long flags,
                        unsigned number)
{
    bool pending = false, any = false;
    if (number == 0) counter_symbol_at(out, symbols, 0);
    for (unsigned place = 4u, unit = 1000u; place-- != 0; unit /= 10u) {
        unsigned digit = number / unit % 10u;
        if (digit == 0) {
            pending = any;
            continue;
        }
        if (pending && flags < 2) counter_symbol_at(out, symbols, 0);
        pending = false;
        any = true;
        if (digit != 1u || place == 0 || flags == 0 || flags == 4
            || (flags == 1 && number >= 20u))
            counter_symbol_at(out, symbols, digit);
        if (place != 0) counter_symbol_at(out, symbols, 9u + place);
    }
}

static bool counter_additive(GeneratedText *out, CounterSpan pairs,
                             unsigned number)
{
    size_t mark = out->length;
    unsigned repeats = 0;
    CounterSpan pair, weight, symbol;
    while (counter_part(&pairs, ',', &pair)) {
        if (!counter_part(&pair, ' ', &weight)
            || !counter_part(&pair, ' ', &symbol)) continue;
        /* The weight may stand on either side of its symbol. */
        long amount = counter_number(weight, -1);
        if (amount < 0) {
            amount = counter_number(symbol, -1);
            symbol = weight;
        }
        if (amount == 0 && number == 0 && out->length == mark)
            counter_symbol(out, symbol);
        for (; amount > 0 && number >= (unsigned long) amount
               && repeats < COUNTER_REPEAT_LIMIT; repeats++) {
            counter_symbol(out, symbol);
            number -= (unsigned) amount;
        }
    }
    return number == 0 && out->length != mark;
}

/* Writes a number's own part in one of the systems. False when the style
   does not reach it. */
static bool counter_represent(GeneratedText *out, CounterSpan system,
                              CounterSpan symbols, CounterSpan additive,
                              int value)
{
    unsigned number = value < 0 ? 0u - (unsigned) value : (unsigned) value;
    size_t count = 0;
    CounterSpan rest = symbols, part = {0};
    while (counter_part(&rest, ' ', &part)) count++;
    if (counter_span_starts(system, "additive"))
        return counter_additive(out, additive, number);
    bool alphabetic = counter_span_starts(system, "alphabetic");
    if (alphabetic || counter_span_starts(system, "numeric")) {
        uint16_t places[32];
        unsigned length = 0;
        if (count < 2u || count > UINT16_MAX || (alphabetic && value <= 0))
            return false;
        do {
            number -= alphabetic;
            places[length++] = (uint16_t) (number % count);
            number /= (unsigned) count;
        } while (number != 0);
        while (length != 0) counter_symbol_at(out, symbols, places[--length]);
        return true;
    }
    if (counter_span_starts(system, "cjk")) {
        if (number > 9999u) return false;
        counter_cjk(out, symbols,
                    counter_number(counter_span_after(system, 3u), 0), number);
        return true;
    }
    if (count == 0) return false;
    if (counter_span_starts(system, "cyclic")) {
        int64_t place = ((int64_t) value - 1) % (int64_t) count;
        counter_symbol_at(out, symbols, (size_t) (
            place < 0 ? place + (int64_t) count : place));
        return true;
    }
    if (counter_span_starts(system, "fixed")) {
        int64_t place = (int64_t) value
            - counter_number(counter_span_after(system, 5u), 1);
        if (place < 0 || place >= (int64_t) count) return false;
        counter_symbol_at(out, symbols, (size_t) place);
        return true;
    }
    if (value <= 0 || (number - 1u) / count >= COUNTER_REPEAT_LIMIT)
        return false;
    for (size_t i = 0; i <= (number - 1u) / count; i++)
        counter_symbol_at(out, symbols, (number - 1u) % count);
    return true;
}

static bool counter_in_range(CounterSpan range, int value)
{
    CounterSpan part, low, high;
    if (range.length == 0 || counter_span_starts(range, "auto")) return true;
    while (counter_part(&range, ',', &part)) {
        if (counter_part(&part, ' ', &low) && counter_part(&part, ' ', &high)
            && counter_number(low, LONG_MIN) <= value
            && counter_number(high, LONG_MAX) >= value) return true;
    }
    return false;
}

/* Puts what the style's `pad` asks for before the digits from `start`; the
   sign from `sign` counts as well. */
static void counter_pad(GeneratedText *out, CounterSpan pad, size_t sign,
                        size_t start)
{
    CounterSpan width, fill;
    if (!counter_part(&pad, ' ', &width) || !counter_part(&pad, ' ', &fill))
        return;
    long wanted = counter_number(width, -1);
    if (wanted < 0) {
        wanted = counter_number(fill, 0);
        fill = width;
    }
    char digits[COUNTER_REPEAT_LIMIT * 4u];
    size_t length = out->length - start;
    const char *text = out->context->generated_scratch;
    size_t have = out->length == sign ? 0
        : utf8_codepoints(text + sign, out->length - sign);
    if (length > sizeof(digits) || wanted <= (long) have
        || wanted > (long) COUNTER_REPEAT_LIMIT) return;
    if (length != 0) memcpy(digits, text + start, length);
    out->length = start;
    for (; have < (size_t) wanted; have++) counter_symbol(out, fill);
    generated_text_add(out, digits, length);
}

/* Writes a number in the named style, or in the one it falls back to. */
static __attribute__((noinline)) void counter_write(
    GeneratedText *out, CounterSpan name, int value)
{
    const Stylesheet *sheet = out->context->sheet;
    for (unsigned attempt = 0; attempt < 8u; attempt++) {
        CounterSpan style = {0};
        if (name.length != 7u || !counter_span_starts(name, "decimal"))
            style = counter_style_find(sheet, name);
        CounterSpan system = counter_descriptor(sheet, style, "system");
        CounterSpan symbols = counter_descriptor(sheet, style, "symbols");
        if (system.length == 0) system = (CounterSpan) {"numeric", 7u};
        if (symbols.length == 0 && counter_span_starts(system, "numeric"))
            symbols = (CounterSpan) {"0 1 2 3 4 5 6 7 8 9", 19u};
        size_t mark = out->length;
        CounterSpan before = {"-", 1u}, after = {0};
        CounterSpan negative = counter_descriptor(sheet, style, "negative");
        if (value < 0 && !counter_span_starts(system, "cyclic")
            && !counter_span_starts(system, "fixed")) {
            if (counter_part(&negative, ' ', &before))
                (void) counter_part(&negative, ' ', &after);
            counter_symbol(out, before);
        }
        size_t start = out->length;
        if (counter_in_range(counter_descriptor(sheet, style, "range"), value)
            && counter_represent(
                out, system, symbols,
                counter_descriptor(sheet, style, "additive-symbols"), value)) {
            counter_pad(out, counter_descriptor(sheet, style, "pad"), mark,
                        start);
            counter_symbol(out, after);
            return;
        }
        out->length = mark;
        name = counter_descriptor(sheet, style, "fallback");
        if (name.length == 0 || attempt == 6u)
            name = (CounterSpan) {"decimal", 7u};
    }
}

/* The number of a list item: that of its place in a list, or its "list-item"
   counter. */
static int list_item_position(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style)
{
    int value = 0;
    if (document_node_is_tag(node, LXB_TAG_LI)
        && layout_node_is_list(node->parent)
        && !counter_named(style_mark(context->sheet, style->marks_id,
                                     STYLE_MARK_COUNTER_INCREMENT),
                          "list-item", true, &value)
        && !counter_named(style_mark(context->sheet, style->marks_id,
                                     STYLE_MARK_COUNTER_SET),
                          "list-item", false, &value)) {
        context->counter_reads++;
        return layout_list_item_ordinal(context, node);
    }
    const LayoutCounterCursor *cursor = layout_counters(
        context, node, PSEUDO_NONE,
        layout_retain_generated_text(context->layout, "list-item", 9u));
    return cursor == NULL || cursor->count == 0 ? 1
        : cursor->values[cursor->count - 1u];
}

static const char *list_marker_text(LayoutContext *context,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *style,
                                    ListStyleType type, size_t *length)
{
    const Stylesheet *sheet = context->sheet;
    int bullet = type == LIST_STYLE_DISC ? 0 : type == LIST_STYLE_CIRCLE ? 1
        : type == LIST_STYLE_SQUARE ? 2 : -1;
    if (bullet >= 0 && context->bullets[bullet].text != NULL) {
        *length = context->bullets[bullet].length;
        return context->bullets[bullet].text;
    }
    GeneratedText out = {.context = context};
    const char *named = type == LIST_STYLE_NAMED
        ? style_mark(sheet, style->marks_id, STYLE_MARK_LIST_TYPE)
        : style_list_type_name(type);
    if (named != NULL && named[0] == '"') {
        generated_text_add(&out, named + 1, strlen(named + 1));
    } else if (named != NULL) {
        CounterSpan name = {named, strlen(named)};
        CounterSpan found = type == LIST_STYLE_DECIMAL ? (CounterSpan) {0}
            : counter_style_find(sheet, name);
        counter_symbol(&out, counter_descriptor(sheet, found, "prefix"));
        /* Bullets are the same for every item, so nothing is counted. */
        counter_write(&out, name,
                      bullet >= 0 ? 1 : list_item_position(context, node, style));
        CounterSpan suffix = counter_descriptor(sheet, found, "suffix");
        if (suffix.length != 0) counter_symbol(&out, suffix);
        else generated_text_add(&out, ". ", 2u);
    }
    const char *text = generated_text_keep(&out);
    *length = text == NULL ? 0 : out.length;
    if (bullet >= 0) {
        context->bullets[bullet].text = text;
        context->bullets[bullet].length = *length;
    }
    return text;
}

/* ---- Content lists ---- */

/* One past the bracket that closes the one at `at`. */
static const char *generated_function_end(const char *at)
{
    unsigned depth = 0;
    char quote = 0;
    for (; *at != '\0'; at++) {
        if (quote != 0) {
            if (*at == '\\' && at[1] != '\0') at++;
            else if (*at == quote) quote = 0;
        } else if (*at == '\'' || *at == '"') {
            quote = *at;
        } else if (*at == '(') {
            depth++;
        } else if (*at == ')' && --depth == 0) {
            return at + 1;
        }
    }
    return at;
}

/* attr(name) or attr(name, "otherwise"); a type may follow the name. */
static void generated_attribute(GeneratedText *out, lxb_dom_node_t *node,
                                CounterSpan name, CounterSpan otherwise)
{
    CounterSpan word = {0};
    if (!counter_part(&name, ' ', &word)) return;
    const char *kept = layout_retain_generated_text(
        out->context->layout, word.text, word.length);
    size_t length = 0;
    const char *value = kept == NULL ? NULL
        : document_attribute(node, kept, &length);
    if (value != NULL) generated_text_add(out, value, length);
    else if (otherwise.length != 0 && (otherwise.text[0] == '"'
                                       || otherwise.text[0] == '\''))
        generated_text_add_string(out, otherwise.text, otherwise.length);
}

/* counter(name, style) or counters(name, "between", style). */
static void generated_counters(GeneratedText *out, lxb_dom_node_t *node,
                               PseudoElement pseudo, CounterSpan name,
                               CounterSpan rest, bool all)
{
    CounterSpan between = {0}, style = {0};
    if (all) (void) counter_part(&rest, ',', &between);
    if (!counter_part(&rest, ',', &style))
        style = (CounterSpan) {"decimal", 7u};
    if (style.length == 4u && counter_span_starts(style, "none")) return;
    const LayoutCounterCursor *cursor = layout_counters(
        out->context, node, pseudo, layout_retain_generated_text(
            out->context->layout, name.text, name.length));
    /* A counter not in scope starts here, at zero. */
    if (cursor == NULL || cursor->count == 0) {
        counter_write(out, style, 0);
        return;
    }
    for (unsigned i = all ? 0 : cursor->count - 1u; i < cursor->count; i++) {
        if (i != 0 && all) counter_symbol(out, between);
        counter_write(out, style, cursor->values[i]);
    }
}

void layout_resolve_generated_text(LayoutContext *context,
                                   lxb_dom_node_t *node, PseudoElement pseudo,
                                   ComputedStyle *style)
{
    if (!style->generated_expression || style->generated_text == NULL) return;
    GeneratedText out = {.context = context};
    unsigned quote_depth = 0;
    for (const char *at = style->generated_text; *at != '\0';) {
        if (*at == '\'' || *at == '"') {
            size_t end = 1u;
            while (at[end] != '\0' && at[end] != *at)
                end += at[end] == '\\' && at[end + 1u] != '\0' ? 2u : 1u;
            end += at[end] != '\0';
            generated_text_add_string(&out, at, end);
            at += end;
            continue;
        }
        const char *token = at;
        while (isalnum((unsigned char) *at) || *at == '-' || *at == '_') at++;
        CounterSpan word = {token, (size_t) (at - token)};
        if (word.length == 0) {
            at++;
            continue;
        }
        if (*at == '(') {
            const char *end = generated_function_end(at);
            CounterSpan name = {0}, rest = {
                at + 1, (size_t) (end - at) - 1u - (end[-1] == ')')
            };
            at = end;
            if (!counter_part(&rest, ',', &name)) continue;
            if (word.length == 4u && counter_span_starts(word, "attr"))
                generated_attribute(&out, node, name, rest);
            else if (word.length <= 8u && counter_span_starts(word, "counter"))
                generated_counters(&out, node, pseudo, name, rest,
                                   word.length == 8u);
            continue;
        }
        static const char quotes[4][4] = {
            "\xe2\x80\x9c", "\xe2\x80\x98", "\xe2\x80\x9d", "\xe2\x80\x99"
        };
        bool opens = counter_span_starts(word, "open-quote");
        bool closes = counter_span_starts(word, "close-quote");
        if (closes && quote_depth != 0) quote_depth--;
        if ((opens || closes) && !style->quotes_none)
            generated_text_add(&out, quotes[(closes ? 2u : 0u)
                                            + (quote_depth != 0)], 3u);
        if (opens) quote_depth++;
    }
    style->generated_text = generated_text_keep(&out);
    style->generated_text_length = (uint16_t)
        (style->generated_text == NULL ? 0 : out.length);
}

/* `marker`, a list item's own style, takes what its ::marker rules set. The
   authored content goes to `marker->generated_text`, NULL when the list
   style decides. False when they remove the marker. */
static bool list_marker_style(LayoutContext *context, lxb_dom_node_t *node,
                              ComputedStyle *marker)
{
    marker->generated_text = NULL;
    marker->generated_text_length = 0;
    if (!style_pseudo_may_generate(context->sheet, PSEUDO_MARKER)) return true;
    ComputedStyle own = style_for_layout_pseudo(context->sheet, node,
                                                PSEUDO_MARKER, marker);
    if (own.font_size == 0 && !own.generated_content) return true;
    if (!own.generated_content) return false;
    marker->color = own.color;
    marker->color_alpha = own.color_alpha;
    marker->font_family = own.font_family;
    marker->font_weight = own.font_weight;
    marker->font_bold = own.font_bold;
    marker->font_scale = own.font_scale;
    marker->font_size = own.font_size;
    marker->font_size_fraction = own.font_size_fraction;
    if (own.generated_text == style_marker_default_text) return true;
    layout_resolve_generated_text(context, node, PSEUDO_MARKER, &own);
    if (own.generated_text == NULL || own.generated_text_length == 0
        || own.generated_image) return false;
    marker->generated_text = own.generated_text;
    marker->generated_text_length = own.generated_text_length;
    return true;
}

/* The loaded picture of the item's list-style-image; NULL without one. */
static const ImageResource *list_marker_picture(LayoutContext *context,
                                                lxb_dom_node_t *node,
                                                const ComputedStyle *style)
{
    const char *source = style_mark(context->sheet, style->marks_id,
                                    STYLE_MARK_LIST_IMAGE);
    if (source == NULL) return NULL;
    if (context->reuse != NULL) context->reuse->pictures_as_content = true;
    const ImageResource *picture = images_find_background_source(
        context->images, node, source, PSEUDO_MARKER);
    if (image_resource_available(picture)
        && image_resource_intrinsic_width(picture) > 0
        && image_resource_intrinsic_height(picture) > 0) return picture;
    layout_note_unresolved_external_visual(
        context, node, source, IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_MARKER);
    return NULL;
}

__attribute__((noinline))
const char *layout_list_marker(LayoutContext *context, lxb_dom_node_t *node,
                               ComputedStyle *marker, ListStyleType *type,
                               size_t *length, const ImageResource **picture)
{
    *length = 0;
    *picture = NULL;
    *type = (ListStyleType) marker->list_style_type;
    if (*type == LIST_STYLE_AUTO)
        *type = (ListStyleType) style_auto_list_type(node);
    if (!list_marker_style(context, node, marker)) {
        *type = LIST_STYLE_NONE;
        return NULL;
    }
    if (marker->generated_text != NULL) {
        *type = LIST_STYLE_NAMED;
        *length = marker->generated_text_length;
    } else if ((*picture = list_marker_picture(context, node, marker))
                   != NULL) {
        *type = LIST_STYLE_DISC;
    } else if (*type != LIST_STYLE_NONE
               && *type != LIST_STYLE_DISCLOSURE_CLOSED
               && *type != LIST_STYLE_DISCLOSURE_OPEN) {
        marker->generated_text = list_marker_text(context, node, marker,
                                                  *type, length);
        if (*type != LIST_STYLE_DISC && *type != LIST_STYLE_CIRCLE
            && *type != LIST_STYLE_SQUARE) *type = LIST_STYLE_NAMED;
        /* A bullet is drawn at a distance of its own. */
        else if (*length != 0) --*length;
    }
    /* The space it ends with is the gap before the text. */
    if (*type == LIST_STYLE_NAMED)
        marker->white_space_mode = WHITE_SPACE_PRE;
    return marker->generated_text;
}

__attribute__((noinline))
int layout_inside_marker_width(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *style)
{
    ComputedStyle marker = *style;
    ListStyleType type;
    size_t length = 0;
    int size = 0;
    const ImageResource *picture = NULL;
    const char *text = layout_list_marker(context, node, &marker, &type,
                                          &length, &picture);
    if (type == LIST_STYLE_NONE) return 0;
    if (picture != NULL)
        return layout_add_coordinate(image_resource_intrinsic_width(picture),
                                     LAYOUT_MARKER_PICTURE_GAP);
    if (type == LIST_STYLE_DISCLOSURE_CLOSED
        || type == LIST_STYLE_DISCLOSURE_OPEN)
        return layout_disclosure_offset(&marker, &size);
    if (type == LIST_STYLE_NAMED)
        return layout_style_text_width(context, &marker, text, length);
    (void) layout_list_symbol_offset(context, &marker, &size);
    return size + computed_style_font_size_fixed(&marker) / 64;
}
