/* Stylesheet lifecycle and the public stylesheet_* build API: build,
   rule batches and parse transactions, sliced parsing, parsed-IR
   capture and replay, appended/removed/adopted sources, head marks and
   truncation, web-font and paint accessors, and destroy. The rest of
   the owner is in src/style_sheet/ (see style_sheet_private.h). */

#include "style_sheet/style_sheet_private.h"

/* Stylesheet construction and mutation are confined to the browser thread.
   A process-wide sequence therefore gives stable-address sheets a cheap
   semantic identity without adding synchronization to the PSP hot path. */
static uint64_t stylesheet_generation_sequence;

uint64_t stylesheet_next_generation(void)
{
    stylesheet_generation_sequence++;
    if (stylesheet_generation_sequence == 0) stylesheet_generation_sequence++;
    return stylesheet_generation_sequence;
}

static void stylesheet_read_trace_environment(Stylesheet *sheet)
{
#ifndef TILEFINCH_NO_TRACE
    sheet->trace_flags = (uint8_t) (
        (getenv("TILEFINCH_TRACE_PAINT") != NULL ? STYLE_TRACE_PAINT : 0u)
        | (getenv("TILEFINCH_TRACE_LAYOUT") != NULL ? STYLE_TRACE_LAYOUT : 0u));
#else
    (void) sheet;
#endif
}

static bool web_font_referrer_policy_normalize(
    const char *policy,
    char normalized[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY])
{
    if (normalized == NULL) return false;
    normalized[0] = '\0';
    if (policy == NULL) return true;
    uint8_t code = tilefinch_referrer_policy_code(policy, strlen(policy), true);
    const char *name = tilefinch_referrer_policy_name(code);
    if (name == NULL
        || strlen(name) >= STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY) return false;
    memcpy(normalized, name, strlen(name) + 1u);
    return true;
}

static bool collect_styles(
    StyleCssParseContext *context, lxb_dom_node_t *root,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    lxb_dom_node_t *node = root;
    while (node != NULL) {
        size_t name_length = 0;
        const char *name = document_element_name(node, &name_length);
        if (name != NULL && span_equal(name, name_length, "style")
            && !stylesheet_parse_style_element(
                   context, node, content_security_policy)) return false;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) {
            node = node->parent;
            if (node == NULL) return true;
        }
        if (node == root) {
            node = node->next;
            root = node;
        } else {
            node = node->next;
        }
    }
    return true;
}

static int compare_rules(const void *left, const void *right)
{
    const StyleRule *a = left;
    const StyleRule *b = right;
    if (a->origin != b->origin) return a->origin < b->origin ? -1 : 1;
    if (a->important != b->important) return a->important ? 1 : -1;
    if (a->layer != b->layer) {
        if (!a->important) {
            if (a->layer == UINT16_MAX) return 1;
            if (b->layer == UINT16_MAX) return -1;
            return (a->layer >> 8) < (b->layer >> 8) ? -1 : 1;
        }
        if (a->layer == UINT16_MAX) return -1;
        if (b->layer == UINT16_MAX) return 1;
        return (a->layer >> 8) > (b->layer >> 8) ? -1 : 1;
    }
    if (a->specificity != b->specificity) return a->specificity < b->specificity ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

static void update_cascade_ranges(Stylesheet *sheet)
{
    for (size_t phase = 0; phase < 4; phase++) {
        sheet->cascade_starts[phase] = sheet->count;
        sheet->cascade_ends[phase] = sheet->count;
    }
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        size_t phase = rule->important
            ? (rule->origin == 0 ? CASCADE_AUTHOR_IMPORTANT
                                 : CASCADE_USER_IMPORTANT)
            : (rule->origin == 0 ? CASCADE_AUTHOR_NORMAL
                                 : CASCADE_USER_NORMAL);
        if (sheet->cascade_starts[phase] == sheet->count) {
            sheet->cascade_starts[phase] = i;
        }
        sheet->cascade_ends[phase] = i + 1;
    }
}

static void stylesheet_rank_layer_children(Stylesheet *sheet,
                                           unsigned parent,
                                           unsigned *next_rank)
{
    for (size_t i = 0; i < sheet->layer_count; i++) {
        if (sheet->layers[i].parent != parent) continue;
        stylesheet_rank_layer_children(sheet, (unsigned) i, next_rank);
        sheet->layers[i].rank = (uint8_t) (*next_rank)++;
    }
}

static void stylesheet_refresh_layer_keys(Stylesheet *sheet)
{
    unsigned next_rank = 1;
    stylesheet_rank_layer_children(sheet, UINT8_MAX, &next_rank);
    for (size_t i = 0; i < sheet->count; i++) {
        if (sheet->rules[i].layer == UINT16_MAX) continue;
        unsigned id = sheet->rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->rules[i].layer =
                ((unsigned) sheet->layers[id].rank << 8) | id;
        }
    }
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        if (sheet->custom_rules[i].layer == UINT_MAX) continue;
        unsigned id = sheet->custom_rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->custom_rules[i].layer =
                ((unsigned) sheet->layers[id].rank << 8) | id;
        }
    }
    for (size_t i = 0; i < sheet->transition_rule_count; i++) {
        if (sheet->transition_rules[i].layer == UINT_MAX) continue;
        unsigned id = sheet->transition_rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->transition_rules[i].layer =
                ((unsigned) sheet->layers[id].rank << 8) | id;
        }
    }
}

static void stylesheet_finalize_rule_order(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    stylesheet_refresh_layer_keys(sheet);
    if (sheet->count > 1) {
        qsort(sheet->rules, sheet->count, sizeof(*sheet->rules),
              compare_rules);
    }
    sheet->focus_rule_index_ready = false;
    sheet->pointer_rule_index_ready = false;
    sheet->has_rule_index_ready = false;
    update_cascade_ranges(sheet);
    sheet->rule_batch_dirty = false;
}

bool stylesheet_build(Stylesheet *sheet, Budget *budget,
                      const PocDocument *document, int viewport_width)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, viewport_width, 272,
                               viewport_width, 272)) return false;
    return stylesheet_build_context(sheet, budget, document, &viewport);
}

bool stylesheet_initialize(
    Stylesheet *sheet, Budget *budget, int viewport_width, int viewport_height,
    int device_width, int device_height)
{
    if (sheet == NULL || budget == NULL || viewport_width <= 0
        || viewport_height <= 0) return false;
    memset(sheet, 0, sizeof(*sheet));
    sheet->budget = budget;
    sheet->build_generation = stylesheet_next_generation();
    sheet->viewport_width = viewport_width;
    sheet->viewport_height = viewport_height;
    sheet->device_width = device_width;
    sheet->device_height = device_height;
    sheet->prefers_dark = stylesheet_prefers_dark_color_scheme();
    sheet->current_layer = UINT_MAX;
    stylesheet_read_trace_environment(sheet);
    sheet->resolve_scratch = budget_calloc(
        budget, 1, sizeof(*sheet->resolve_scratch));
    return sheet->resolve_scratch != NULL;
}

static TILEFINCH_OUT_OF_LINE bool stylesheet_initialize_document(
    Stylesheet *sheet, Budget *budget, const PocDocument *document,
    const ViewportContext *viewport, bool defer_document_rules)
{
    if (sheet == NULL || budget == NULL || document == NULL
        || document->html == NULL || viewport == NULL
        || viewport->css_width <= 0 || viewport->css_height <= 0) return false;
    if (!stylesheet_initialize(
            sheet, budget, viewport->css_width, viewport->css_height,
            viewport->screen_width > 0
                ? viewport->screen_width : viewport->device_width,
            viewport->screen_height > 0
                ? viewport->screen_height : viewport->device_height)) {
        return false;
    }
    sheet->block_inline_style_attributes =
        !tilefinch_csp_allows_style_attribute(
            &document->content_security_policy);
    sheet->noscript_rendered = document->noscript_rendered;
    sheet->font_text_pages = document->font_text_pages;
    sheet->font_primary_page = document->font_primary_page;
    sheet->api_registrations = document->registered_properties;
    sheet->noscript_images = document->noscript_images;
    sheet->document_rules_deferred = defer_document_rules;
    for (const DocumentRegisteredProperty *property = document->registered_properties;
         property != NULL; property = property->next) {
        if (!stylesheet_register_api_property(sheet, property)) {
            stylesheet_destroy(sheet);
            return false;
        }
    }
    return true;
}

bool stylesheet_build_context(Stylesheet *sheet, Budget *budget,
                              const PocDocument *document,
                              const ViewportContext *viewport)
{
    if (!stylesheet_initialize_document(sheet, budget, document, viewport,
                                        false)) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    StyleCssParseContext parse = {
        .sheet = sheet,
        .discover_font_faces = true
    };
    bool parsed = collect_styles(
        &parse, root, &document->content_security_policy);
    parsed = parsed && style_css_parse_context_finish(&parse);
    if (!parsed) {
        style_css_parse_context_dispose(&parse);
        stylesheet_destroy(sheet);
        return false;
    }
    stylesheet_finalize_rule_order(sheet);
    /* Adopted sheets cascade after every document source. */
    if (!stylesheet_add_adopted_sheets(sheet, document)) {
        stylesheet_destroy(sheet);
        return false;
    }
    return true;
}

bool stylesheet_build_context_deferred(
    Stylesheet *sheet, Budget *budget, const PocDocument *document,
    const ViewportContext *viewport)
{
    return stylesheet_initialize_document(sheet, budget, document, viewport,
                                          true);
}

bool stylesheet_reset_document_rules(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->viewport_width <= 0 || sheet->viewport_height <= 0) {
        return false;
    }
    Budget *budget = sheet->budget;
    int viewport_width = sheet->viewport_width;
    int viewport_height = sheet->viewport_height;
    int device_width = sheet->device_width;
    int device_height = sheet->device_height;
    bool block_inline_style_attributes =
        sheet->block_inline_style_attributes;
    bool noscript_rendered = sheet->noscript_rendered;
    uint64_t font_text_pages = sheet->font_text_pages;
    uint8_t font_primary_page = sheet->font_primary_page;
    const DocumentRegisteredProperty *api_registrations = sheet->api_registrations;
    ImageNoscriptStore *noscript_images = sheet->noscript_images;
    stylesheet_destroy(sheet);
    bool initialized = stylesheet_initialize(
        sheet, budget, viewport_width, viewport_height, device_width,
        device_height);
    if (initialized) {
        sheet->document_rules_deferred = true;
        sheet->block_inline_style_attributes =
            block_inline_style_attributes;
        sheet->noscript_rendered = noscript_rendered;
        sheet->font_text_pages = font_text_pages;
        sheet->font_primary_page = font_primary_page;
        sheet->api_registrations = api_registrations;
        sheet->noscript_images = noscript_images;
        for (const DocumentRegisteredProperty *property = api_registrations;
             property != NULL; property = property->next) {
            if (!stylesheet_register_api_property(sheet, property)) {
                stylesheet_destroy(sheet);
                return false;
            }
        }
    }
    return initialized;
}

bool stylesheet_retarget_viewport(Stylesheet *sheet, int viewport_width,
                                  int viewport_height)
{
    if (sheet == NULL || viewport_width <= 0 || viewport_height <= 0
        || sheet->has_viewport_media_query) {
        return false;
    }
    if (sheet->viewport_width != viewport_width
        || sheet->viewport_height != viewport_height) {
        sheet->viewport_width = viewport_width;
        sheet->viewport_height = viewport_height;
        sheet->build_generation = stylesheet_next_generation();
    }
    return true;
}

bool stylesheet_begin_rule_batch(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_batch_active) {
        return false;
    }
    stylesheet_suffix_state_begin(sheet);
    sheet->rule_batch_active = true;
    sheet->rule_batch_dirty = false;
    return true;
}

bool stylesheet_end_rule_batch(Stylesheet *sheet)
{
    if (sheet == NULL || !sheet->rule_batch_active) return false;
    sheet->rule_batch_active = false;
    if (sheet->rule_batch_dirty) stylesheet_finalize_rule_order(sheet);
    stylesheet_suffix_state_finish(sheet, true);
    return true;
}

bool stylesheet_add_css(Stylesheet *sheet, const char *css, size_t length)
{
    return stylesheet_add_css_from_context(
        sheet, css, length, NULL, NULL, NULL);
}

void stylesheet_enable_static_custom_element_fallback(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->static_custom_element_fallback) return;
    sheet->static_custom_element_fallback = true;
    /* Matching changed without changing retained rules. Give layout/style
       reuse the same generation signal as an authored stylesheet mutation. */
    sheet->build_generation = stylesheet_next_generation();
}

bool stylesheet_add_css_from(Stylesheet *sheet, const char *css,
                             size_t length, const char *source_base_url)
{
    return stylesheet_add_css_from_context(
        sheet, css, length, source_base_url, NULL, NULL);
}

typedef bool (*StylesheetParseBody)(StyleCssParseContext *, const void *);

/* One parse scope owns scratch/origin restoration and suffix-index lifetime.
   As before, a rejected suffix may retain valid preceding rules: this is not
   an atomic rollback of authored declarations. */
static bool stylesheet_run_parse_transaction(
    Stylesheet *sheet, const char *base, const char *policy, unsigned origin,
    bool discover_font_faces, StyleParsedIrBuilder *parsed_ir,
    StylesheetParseBody body, const void *input)
{
    StyleResolveScratch saved_scratch = *sheet->resolve_scratch;
    unsigned saved_origin = sheet->current_origin;
    bool own_suffix_state = !sheet->rule_batch_active;
    if (own_suffix_state) stylesheet_suffix_state_begin(sheet);
    sheet->current_origin = origin;
    sheet->resolve_scratch->current_image_source_base = base;
    sheet->resolve_scratch->current_image_source_referrer_policy = policy;
    sheet->resolve_scratch->current_image_source_slot = 0;
    StyleCssParseContext parse = {
        .sheet = sheet, .parsed_ir = parsed_ir,
        .discover_font_faces = discover_font_faces
    };
    bool parsed = body(&parse, input);
    parsed = parsed && style_css_parse_context_finish(&parse);
    if (!parsed) style_css_parse_context_dispose(&parse);
    sheet->current_origin = saved_origin;
    *sheet->resolve_scratch = saved_scratch;
    if (parsed) {
        sheet->rule_batch_dirty = true;
        tilefinch_platform_trace_step("css-rule-order");
        if (!sheet->rule_batch_active) stylesheet_finalize_rule_order(sheet);
    }
    tilefinch_platform_trace_step("css-suffix-finish");
    if (own_suffix_state) stylesheet_suffix_state_finish(sheet, parsed);
    tilefinch_platform_trace_step("css-added");
    return parsed;
}

/* One source's parse: its policy is installed for the transaction and the
   enclosing policy restored afterwards, so it cannot outlive the source. */
static bool stylesheet_run_source_transaction(
    Stylesheet *sheet, const StyleSourceOptions *source, const char *base,
    const char *policy, StyleParsedIrBuilder *parsed_ir,
    StylesheetParseBody body, const void *input)
{
    StyleSourceOptions enclosing = sheet->source;
    sheet->source = source != NULL ? *source : (StyleSourceOptions) {0};
    bool parsed = stylesheet_run_parse_transaction(sheet, base, policy,
        sheet->current_origin, true, parsed_ir, body, input);
    sheet->source = enclosing;
    return parsed;
}

typedef struct { const char *css; size_t length; } StyleCssTextInput;

static bool stylesheet_parse_text_body(StyleCssParseContext *parse,
                                       const void *opaque)
{
    const StyleCssTextInput *input = opaque;
    TILEFINCH_WORK_ADD(css_bytes, input->length);
    return style_parse_css_range(parse, input->css, 0, input->length);
}

typedef struct {
    lxb_dom_node_t *const *elements;
    size_t count;
    const TilefinchContentSecurityPolicy *policy;
} StyleElementsInput;

static bool stylesheet_parse_elements_body(StyleCssParseContext *parse,
                                           const void *opaque)
{
    const StyleElementsInput *input = opaque;
    bool parsed = true;
    for (size_t i = 0; parsed && i < input->count; i++) {
        lxb_dom_node_t *element = input->elements[i];
        size_t name_length = 0;
        const char *name = document_element_name(element, &name_length);
        /* The caller hands over only <style> elements. */
        parsed = name != NULL && span_equal(name, name_length, "style")
            && stylesheet_parse_style_element(parse, element, input->policy);
    }
    return parsed;
}

static bool stylesheet_add_css_from_context_internal(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, StyleParsedIrBuilder *parsed_ir)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return false;
    /* Empty response bodies are valid stylesheets.  Some transports expose
       them as a non-NULL sentinel while deterministic replay naturally uses
       { NULL, 0 }; both representations must be equivalent.  Returning
       before dropping the index also makes a semantic no-op allocation-free. */
    if (length == 0) return true;
    /* External UTF-8 byte streams consume their signature during decoding.
       Do not turn it into part of the first selector, or strip U+FEFF from
       authored CSS strings / the middle of a source. */
    if (source_base_url != NULL && length >= 3u
        && memcmp(css, "\xef\xbb\xbf", 3u) == 0) {
        css += 3;
        length -= 3u;
        if (length == 0) return true;
    }
    /* Parsing can append some valid rules before rejecting a malformed
       suffix.  Invalidate observers before the first possible mutation,
       including that conservative failure case. */
    sheet->build_generation = stylesheet_next_generation();
    char normalized_policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    const char *retained_policy = NULL;
    if (source_base_url != NULL) {
        if (!web_font_referrer_policy_normalize(
                source_referrer_policy, normalized_policy)) return false;
        retained_policy = normalized_policy;
    }
    StyleCssTextInput input = {css, length};
    return stylesheet_run_source_transaction(sheet, source, source_base_url,
        retained_policy, parsed_ir, stylesheet_parse_text_body, &input);
}

bool stylesheet_add_css_from_context(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source)
{
    return stylesheet_add_css_from_context_internal(
        sheet, css, length, source_base_url, source_referrer_policy, source,
        NULL);
}

struct StyleCssSlicedParse {
    Stylesheet *sheet;
    const char *css;
    size_t length;
    char *base;
    char policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    StyleSourceOptions source;
    StyleResolveScratch scratch;
    unsigned origin;
    StyleCssParseContext parse;
    bool own_batch;
    bool started;
    bool finished;
    bool failed;
};

/* Installs the source's parse policy, origin and resolve scratch for one
   slice, as stylesheet_run_parse_transaction does for a whole parse, and
   hands the enclosing values back in the out parameters. */
static void stylesheet_sliced_parse_enter(
    StyleCssSlicedParse *sliced, StyleSourceOptions *enclosing_source,
    StyleResolveScratch *enclosing_scratch, unsigned *enclosing_origin)
{
    Stylesheet *sheet = sliced->sheet;
    *enclosing_source = sheet->source;
    *enclosing_scratch = *sheet->resolve_scratch;
    *enclosing_origin = sheet->current_origin;
    sheet->source = sliced->source;
    *sheet->resolve_scratch = sliced->scratch;
    sheet->current_origin = sliced->origin;
}

static void stylesheet_sliced_parse_leave(
    StyleCssSlicedParse *sliced, const StyleSourceOptions *enclosing_source,
    const StyleResolveScratch *enclosing_scratch, unsigned enclosing_origin)
{
    Stylesheet *sheet = sliced->sheet;
    sliced->scratch = *sheet->resolve_scratch;
    sheet->source = *enclosing_source;
    *sheet->resolve_scratch = *enclosing_scratch;
    sheet->current_origin = enclosing_origin;
}

StyleCssSlicedParse *stylesheet_sliced_parse_begin(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return NULL;
    StyleCssSlicedParse *sliced = budget_calloc(
        sheet->budget, 1u, sizeof(*sliced));
    if (sliced == NULL) return NULL;
    if (source_base_url != NULL && length >= 3u
        && memcmp(css, "\xef\xbb\xbf", 3u) == 0) {
        css += 3;
        length -= 3u;
    }
    if (source_base_url != NULL) {
        size_t base_length = strlen(source_base_url);
        sliced->base = budget_malloc(sheet->budget, base_length + 1u);
        if (sliced->base == NULL
            || !web_font_referrer_policy_normalize(
                   source_referrer_policy, sliced->policy)) {
            budget_free(sheet->budget, sliced->base);
            budget_free(sheet->budget, sliced);
            return NULL;
        }
        memcpy(sliced->base, source_base_url, base_length + 1u);
    }
    sliced->sheet = sheet;
    sliced->css = css;
    sliced->length = length;
    if (source != NULL) sliced->source = *source;
    sliced->scratch = *sheet->resolve_scratch;
    sliced->scratch.current_image_source_base = sliced->base;
    sliced->scratch.current_image_source_referrer_policy =
        sliced->base != NULL ? sliced->policy : NULL;
    sliced->scratch.current_image_source_slot = 0;
    sliced->origin = sheet->current_origin;
    sliced->parse = (StyleCssParseContext) {
        .sheet = sheet, .discover_font_faces = true
    };
    return sliced;
}

StyleCssSliceResult stylesheet_sliced_parse_step(
    StyleCssSlicedParse *sliced, uint64_t deadline_us)
{
    if (sliced == NULL || sliced->failed) return STYLE_CSS_SLICE_FAILED;
    if (sliced->finished) return STYLE_CSS_SLICE_DONE;
    Stylesheet *sheet = sliced->sheet;
    if (!sliced->started) {
        if (sliced->length == 0) {
            sliced->finished = true;
            return STYLE_CSS_SLICE_DONE;
        }
        /* The batch defers rule ordering and index rebuilds to the end of
           the source, as one whole parse inside the loader's batch would.
           The sheet resolves no style until the parse finishes. */
        if (!sheet->rule_batch_active) {
            if (!stylesheet_begin_rule_batch(sheet)) {
                sliced->failed = true;
                return STYLE_CSS_SLICE_FAILED;
            }
            sliced->own_batch = true;
        }
        sheet->build_generation = stylesheet_next_generation();
        sliced->started = true;
        TILEFINCH_WORK_ADD(css_bytes, sliced->length);
    }
    StyleSourceOptions enclosing_source;
    StyleResolveScratch enclosing_scratch;
    unsigned enclosing_origin = 0;
    stylesheet_sliced_parse_enter(sliced, &enclosing_source,
                                  &enclosing_scratch, &enclosing_origin);
    StyleCssParseContext *parse = &sliced->parse;
    parse->resuming = parse->suspended;
    parse->suspended = false;
    parse->slice_items = 0;
    parse->slice_deadline_us = deadline_us != 0 ? deadline_us : 1u;
    bool parsed = style_parse_css_range(parse, sliced->css, 0, sliced->length);
    parse->slice_deadline_us = 0;
    /* A resume that could not descend its recorded path would skip rules. */
    if (parse->resuming) parsed = false;
    bool more = parsed && parse->suspended;
    if (parsed && !more) {
        parsed = style_css_parse_context_finish(parse);
        if (parsed) sheet->rule_batch_dirty = true;
    }
    stylesheet_sliced_parse_leave(sliced, &enclosing_source,
                                  &enclosing_scratch, enclosing_origin);
    if (!parsed) {
        sliced->failed = true;
        return STYLE_CSS_SLICE_FAILED;
    }
    if (more) return STYLE_CSS_SLICE_MORE;
    sliced->finished = true;
    if (sliced->own_batch) {
        sliced->own_batch = false;
        if (!stylesheet_end_rule_batch(sheet)) {
            sliced->failed = true;
            return STYLE_CSS_SLICE_FAILED;
        }
    }
    sheet->build_generation = stylesheet_next_generation();
    return STYLE_CSS_SLICE_DONE;
}

size_t stylesheet_sliced_parse_progress(const StyleCssSlicedParse *sliced)
{
    if (sliced == NULL) return 0;
    if (sliced->finished) return sliced->length;
    const StyleCssParseContext *parse = &sliced->parse;
    unsigned level = parse->resume_levels - 1u;
    return level < STYLE_CSS_RESUME_DEPTH ? parse->resume_at[level] : 0;
}

void stylesheet_sliced_parse_release(StyleCssSlicedParse *sliced)
{
    if (sliced == NULL) return;
    Stylesheet *sheet = sliced->sheet;
    if (!sliced->finished) {
        /* Abandoned midway: the rules parsed so far stay, as after a
           rejected suffix, and the caller discards or rebuilds the sheet. */
        style_css_parse_context_dispose(&sliced->parse);
        if (sliced->own_batch) (void) stylesheet_end_rule_batch(sheet);
    }
    budget_free(sheet->budget, sliced->base);
    budget_free(sheet->budget, sliced);
}

static void style_parsed_ir_builder_finish(
    StyleParsedIrBuilder *builder, int viewport_width, int viewport_height,
    size_t source_length, bool parsed,
    unsigned char **ir_data, size_t *ir_length)
{
    if (builder == NULL || builder->budget == NULL
        || ir_data == NULL || ir_length == NULL) return;
    if (parsed && builder->eligible && builder->operation_count != 0
        && builder->operation_count <= UINT32_MAX
        && builder->length <= UINT32_MAX
        /* A response cache keeps IR only when it beats the source; a
           constructed sheet's IR stands in for its parse (see
           stylesheet_parse_adopted_sheet) and is bounded there. */
        && (builder->length < source_length || builder->container_scopes)) {
        unsigned char *result = budget_realloc(
            builder->budget, builder->data, builder->length);
        if (result != NULL) {
            StyleParsedIrHeader header = {
                .magic = STYLE_PARSED_IR_MAGIC,
                .version = STYLE_PARSED_IR_VERSION,
                .flags = (uint16_t) (
                    stylesheet_prefers_dark_color_scheme()
                         ? STYLE_PARSED_IR_PREFERS_DARK : 0),
                .viewport_width = (uint32_t) viewport_width,
                .viewport_height = (uint32_t) viewport_height,
                .operation_count = (uint32_t) builder->operation_count,
                .payload_bytes = (uint32_t) (
                    builder->length - sizeof(StyleParsedIrHeader))
            };
            memcpy(result, &header, sizeof(header));
            *ir_data = result;
            *ir_length = builder->length;
            builder->data = NULL;
        }
    }
    budget_free(builder->budget, builder->data);
    builder->data = NULL;
}

static bool stylesheet_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, bool container_scopes,
    unsigned char **ir_data, size_t *ir_length);

bool stylesheet_add_css_from_context_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source,
    unsigned char **ir_data, size_t *ir_length)
{
    return stylesheet_capture_ir(sheet, css, length, source_base_url,
                                 source_referrer_policy, source, false,
                                 ir_data, ir_length);
}

static bool stylesheet_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, bool container_scopes,
    unsigned char **ir_data, size_t *ir_length)
{
    if (ir_data != NULL) *ir_data = NULL;
    if (ir_length != NULL) *ir_length = 0;
    if (sheet == NULL || sheet->budget == NULL
        || ir_data == NULL || ir_length == NULL) return false;
    StyleParsedIrBuilder builder = {
        .budget = sheet->budget,
        .length = sizeof(StyleParsedIrHeader),
        /* Finish retains only IR smaller than the source. Stop growing as
           soon as that is impossible; later operations cannot shrink it. */
        .maximum_length = length > STYLE_PARSED_IR_MAX_BYTES
                || container_scopes
            ? STYLE_PARSED_IR_MAX_BYTES : (length != 0 ? length - 1u : 0),
        .eligible = length > sizeof(StyleParsedIrHeader),
        .container_scopes = container_scopes
    };
    bool parsed = stylesheet_add_css_from_context_internal(
        sheet, css, length, source_base_url, source_referrer_policy, source,
        &builder);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_STYLESHEETS") != NULL) {
        fprintf(stderr,
                "tilefinch-stylesheet-ir action=capture parsed=%d "
                "eligible=%d operations=%zu bytes=%zu\n",
                parsed, builder.eligible, builder.operation_count,
                builder.length);
    }
#endif
    tilefinch_platform_trace_step("css-ir-finish");
    style_parsed_ir_builder_finish(
        &builder, sheet->viewport_width, sheet->viewport_height, length,
        parsed,
        ir_data, ir_length);
    tilefinch_platform_trace_step("css-ir-done");
    return parsed;
}

static bool stylesheet_parsed_ir_validate(
    const Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length,
    StyleParsedIrHeader *header_out)
{
    if (sheet == NULL || ir_data == NULL
        || ir_length < sizeof(StyleParsedIrHeader)
        || ir_length > STYLE_PARSED_IR_MAX_BYTES) return false;
    StyleParsedIrHeader header;
    memcpy(&header, ir_data, sizeof(header));
    if (header.magic != STYLE_PARSED_IR_MAGIC
        || header.version != STYLE_PARSED_IR_VERSION
        || (header.flags & ~STYLE_PARSED_IR_PREFERS_DARK) != 0
        || ((header.flags & STYLE_PARSED_IR_PREFERS_DARK) != 0)
               != stylesheet_prefers_dark_color_scheme()
        || header.operation_count == 0
        || header.operation_count
               > STYLE_PARSED_IR_MAX_BYTES
                   / (sizeof(StyleParsedIrOperation) + 1u)
        || header.viewport_width != (uint32_t) sheet->viewport_width
        || header.viewport_height != (uint32_t) sheet->viewport_height
        || header.payload_bytes != ir_length - sizeof(header)) return false;
    size_t at = sizeof(header);
    size_t container_depth = 0;
    for (size_t i = 0; i < header.operation_count; i++) {
        if (sizeof(StyleParsedIrOperation) > ir_length - at) return false;
        StyleParsedIrOperation operation;
        memcpy(&operation, ir_data + at, sizeof(operation));
        at += sizeof(operation);
        if (operation.kind > STYLE_PARSED_IR_KEYFRAMES
            || operation.selector_length == 0
            || operation.selector_length > ir_length - at) return false;
        /* Scopes must nest within the replay's fixed stack. */
        if (operation.kind == STYLE_PARSED_IR_CONTAINER_BEGIN) {
            if (++container_depth > STYLE_PARSED_IR_CONTAINER_DEPTH)
                return false;
        } else if (operation.kind == STYLE_PARSED_IR_CONTAINER_END) {
            if (container_depth == 0) return false;
            container_depth--;
        }
        at += operation.selector_length;
        if (operation.declaration_length > ir_length - at) return false;
        at += operation.declaration_length;
    }
    if (at != ir_length || container_depth != 0) return false;
    if (header_out != NULL) *header_out = header;
    return true;
}

bool stylesheet_parsed_ir_matches(
    const Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length)
{
    return stylesheet_parsed_ir_validate(
        sheet, ir_data, ir_length, NULL);
}

StyleParsedIrApplyResult stylesheet_add_parsed_ir_from_context(
    Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, size_t *operation_count)
{
    if (operation_count != NULL) *operation_count = 0;
    StyleParsedIrHeader header;
    if (sheet == NULL || sheet->budget == NULL
        || style_source_options_active(source)
        || !stylesheet_parsed_ir_validate(
               sheet, ir_data, ir_length, &header)) {
        return STYLE_PARSED_IR_REJECTED;
    }
    char normalized_policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    const char *retained_policy = NULL;
    if (source_base_url != NULL) {
        if (!web_font_referrer_policy_normalize(
                source_referrer_policy, normalized_policy)) {
            return STYLE_PARSED_IR_FAILED;
        }
        retained_policy = normalized_policy;
    }
    sheet->build_generation = stylesheet_next_generation();
    StyleParsedIrInput input = {ir_data, header.operation_count};
    if (!stylesheet_run_source_transaction(sheet, source, source_base_url,
            retained_policy, NULL, stylesheet_parse_ir_body, &input)) {
        return STYLE_PARSED_IR_FAILED;
    }
    if (operation_count != NULL) *operation_count = header.operation_count;
    return STYLE_PARSED_IR_APPLIED;
}

/* What the text's at-rules leave in the sheet, as STYLE_SOURCE_*: plain
   when the only ones are conditions, scopes and keyframes. A <style>'s
   (`document`) may also be others the parser skips. */
static uint8_t stylesheet_text_at_rules(const char *css, size_t length,
                                        bool document)
{
    uint8_t kind = STYLE_SOURCE_PLAIN;
    if (css == NULL || length == 0) return kind;
    static const char *const plain[] = {
        "media", "supports", "keyframes", "-webkit-keyframes"
    };
    static const char *const bound[] = {
        "import", "font-face", "position-try", "counter-style"
    };
    static const char *const tables[] = {"layer", "property"};
    const char *const *names = document ? bound : plain;
    size_t name_count = document ? sizeof(bound) / sizeof(bound[0])
                                 : sizeof(plain) / sizeof(plain[0]);
    for (size_t i = 0; i < length; i++) {
        const char *found = memchr(css + i, '@', length - i);
        if (found == NULL) break;
        i = (size_t) (found - css);
        size_t end = i + 1;
        while (end < length && (isalnum((unsigned char) css[end])
                                || css[end] == '-' || css[end] == '_'))
            end++;
        size_t name_length = end - i - 1;
        bool known = false;
        for (size_t a = 0; !known && a < name_count; a++)
            known = strlen(names[a]) == name_length
                && strncasecmp(css + i + 1, names[a], name_length) == 0;
        if (known == document) return STYLE_SOURCE_BOUND;
        for (size_t a = 0; document && a < 2u; a++)
            if (strlen(tables[a]) == name_length
                && strncasecmp(css + i + 1, tables[a], name_length) == 0)
                kind = STYLE_SOURCE_TABLES_LAST;
        i = end - 1;
    }
    return kind;
}

bool stylesheet_style_source_removable(const Stylesheet *sheet,
                                       const lxb_dom_node_t *element)
{
    size_t documents = sheet->style_source_count
        - sheet->scopes.adopted_source_count;
    for (size_t i = 0; i < documents; i++)
        if (sheet->style_source_nodes[i] == element)
            return sheet->style_source_plain[i] != STYLE_SOURCE_BOUND;
    return false;
}

void stylesheet_close_source_tables(Stylesheet *sheet)
{
    for (size_t i = 0; i < sheet->style_source_count; i++)
        if (sheet->style_source_plain[i] == STYLE_SOURCE_TABLES_LAST)
            sheet->style_source_plain[i] = STYLE_SOURCE_BOUND;
    for (size_t i = 0; i < sheet->registered_property_count; i++)
        sheet->registered_properties[i].last_source = false;
}

/* Takes back the layers and registrations of the last source that added
   any: no other source has used the tables since. */
static void stylesheet_undo_source_tables(Stylesheet *sheet)
{
    if (sheet->layer_count > sheet->style_source_last_layers)
        sheet->layer_count = sheet->style_source_last_layers;
    size_t kept = 0;
    for (size_t i = 0; i < sheet->registered_property_count; i++)
        if (!sheet->registered_properties[i].last_source)
            sheet->registered_properties[kept++] =
                sheet->registered_properties[i];
    sheet->registered_property_count = kept;
}

static void stylesheet_head_mark_note(Stylesheet *sheet,
                                      const lxb_dom_node_t *element);

static void stylesheet_track_style_source(Stylesheet *sheet,
                                          const lxb_dom_node_t *element)
{
    if (sheet == NULL || element == NULL) return;
    stylesheet_head_mark_note(sheet, element);
    if (sheet->style_sources_bounded_out) return;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] == element) return;
    }
    if (sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT) {
        sheet->style_sources_bounded_out = true;
        return;
    }
    sheet->style_source_first_order[sheet->style_source_count] =
        sheet->next_order;
    sheet->style_source_revisions[sheet->style_source_count] = 0;
    sheet->style_source_plain[sheet->style_source_count] = false;
    sheet->style_source_nodes[sheet->style_source_count++] = element;
}

void stylesheet_note_style_source(Stylesheet *sheet,
                                  const lxb_dom_node_t *element)
{
    if (sheet != NULL) stylesheet_close_source_tables(sheet);
    stylesheet_track_style_source(sheet, element);
}

void stylesheet_note_style_element(Stylesheet *sheet,
                                   const lxb_dom_node_t *element)
{
    if (sheet == NULL || element == NULL) return;
    stylesheet_track_style_source(sheet, element);
    size_t at = sheet->style_source_count;
    while (at != 0 && sheet->style_source_nodes[at - 1u] != element) at--;
    size_t length = 0;
    const char *css = document_cssom_sheet_text(element, &length);
    uint8_t kind = stylesheet_text_at_rules(css, length, true);
    for (const lxb_dom_node_t *child = css == NULL ? element->first_child : NULL;
         kind != STYLE_SOURCE_BOUND && child != NULL; child = child->next) {
        const char *text = document_text_data((lxb_dom_node_t *) child, &length);
        uint8_t part = stylesheet_text_at_rules(text, length, true);
        if (part != STYLE_SOURCE_PLAIN) kind = part;
    }
    if (kind != STYLE_SOURCE_PLAIN) {
        stylesheet_close_source_tables(sheet);
        sheet->style_source_last_layers = (uint16_t) sheet->layer_count;
    }
    if (at != 0) sheet->style_source_plain[at - 1u] = kind;
}

/* The summary follows the rules that are left when a source leaves. */
static void stylesheet_note_keyframes(Stylesheet *sheet)
{
    bool found = false;
    for (size_t i = 0; !found && i < sheet->transition_rule_count; i++)
        found = sheet->transition_rules[i].kind == STYLE_KEYFRAMES;
    sheet->has_motion_keyframes = found;
}

static bool stylesheet_css_mentions(const char *css, size_t length,
                                    const char *word)
{
    size_t word_length = strlen(word);
    for (size_t i = 0; word_length <= length && i <= length - word_length;
         i++) {
        if (strncasecmp(css + i, word, word_length) == 0) return true;
    }
    return false;
}

bool stylesheet_constructed_text_plain(const char *css, size_t length)
{
    if (css == NULL || length == 0) return true;
    return stylesheet_text_at_rules(css, length, false) == STYLE_SOURCE_PLAIN
        && !stylesheet_css_mentions(css, length, ":root")
        && !stylesheet_css_mentions(css, length, "rtl")
        && !stylesheet_css_mentions(css, length, "override");
}

bool stylesheet_constructed_sheet_plain(const lxb_dom_node_t *sheet)
{
    if (sheet == NULL) return false;
    size_t length = 0;
    const char *css = document_cssom_sheet_text(sheet, &length);
    if (css == NULL) {
        lxb_dom_node_t *child = sheet->first_child;
        /* The builders parse a multi-child sheet as a <style> element. */
        if (child != NULL && child->next != NULL) return false;
        css = child == NULL ? NULL : document_text_data(child, &length);
    }
    return stylesheet_constructed_text_plain(css, length);
}

size_t stylesheet_style_source_count(const Stylesheet *sheet)
{
    return sheet == NULL ? 0 : sheet->style_source_count;
}

bool stylesheet_style_source_within(const Stylesheet *sheet,
                                    const lxb_dom_node_t *root)
{
    if (sheet == NULL || root == NULL) return false;
    size_t documents = sheet->style_source_count
        - sheet->scopes.adopted_source_count;
    for (size_t i = 0; i < documents; i++)
        for (const lxb_dom_node_t *at = sheet->style_source_nodes[i];
             at != NULL; at = at->parent)
            if (at == root) return true;
    return false;
}

bool stylesheet_style_source_known(const Stylesheet *sheet,
                                   const lxb_dom_node_t *element)
{
    if (sheet == NULL || element == NULL) return false;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] == element) return true;
    }
    return false;
}

void stylesheet_append_result_release(Stylesheet *sheet,
                                      StylesheetAppendResult *result)
{
    if (sheet == NULL || result == NULL) return;
    budget_free(sheet->budget, result->remap);
    result->remap = NULL;
    budget_free(sheet->budget, result->appended);
    result->appended = NULL;
    result->appended_count = 0;
}

static unsigned stylesheet_inserted_rule_order(
    unsigned order, unsigned tail_start, unsigned boundary, unsigned count)
{
    if (order == UINT_MAX) return order;
    if (order >= tail_start) return order - tail_start + boundary;
    return order >= boundary ? order + count : order;
}

static int stylesheet_compare_revert_order(const void *a, const void *b)
{
    unsigned left = ((const StyleRevertRuleMask *) a)->order;
    unsigned right = ((const StyleRevertRuleMask *) b)->order;
    return (left > right) - (left < right);
}

typedef struct {
    lxb_dom_node_t *const *elements;
    size_t count;
    const TilefinchContentSecurityPolicy *policy;
} StyleAppendElementsInput;

static bool stylesheet_append_elements_source(Stylesheet *sheet,
                                              void *opaque)
{
    const StyleAppendElementsInput *input = opaque;
    return stylesheet_append_style_elements(
        sheet, input->elements, input->count, input->policy);
}

bool stylesheet_append_style_elements_tracked(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t after_source, StylesheetAppendResult *result)
{
    StyleAppendElementsInput input = {
        elements, count, content_security_policy
    };
    return stylesheet_append_sources_tracked(
        sheet, stylesheet_append_elements_source, &input, after_source,
        result);
}

/* The first order of the user rules that follow every author rule below
   `tail_start` (stylesheet_add_user_css ends a built sheet), or
   `tail_start` when no user rule does. */
static unsigned stylesheet_trailing_user_order(const Stylesheet *sheet,
                                               unsigned tail_start)
{
    bool author = false;
    unsigned last_author = 0;
#define STYLE_NOTE_AUTHOR(origin_value, order_value) do { \
        unsigned noted = (order_value); \
        if ((origin_value) == 0 && noted < tail_start \
            && (!author || noted > last_author)) { \
            author = true; \
            last_author = noted; \
        } \
    } while (0)
    for (size_t i = 0; i < sheet->count; i++)
        STYLE_NOTE_AUTHOR(sheet->rules[i].origin, sheet->rules[i].order);
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        STYLE_NOTE_AUTHOR(sheet->custom_rules[i].origin,
                          sheet->custom_rules[i].order >> 8);
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        STYLE_NOTE_AUTHOR(sheet->transition_rules[i].origin,
                          sheet->transition_rules[i].order >> 8);
#undef STYLE_NOTE_AUTHOR
    unsigned first = tail_start;
#define STYLE_NOTE_USER(origin_value, order_value) do { \
        unsigned noted = (order_value); \
        if ((origin_value) != 0 && noted < first \
            && (!author || noted > last_author)) first = noted; \
    } while (0)
    for (size_t i = 0; i < sheet->count; i++)
        STYLE_NOTE_USER(sheet->rules[i].origin, sheet->rules[i].order);
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        STYLE_NOTE_USER(sheet->custom_rules[i].origin,
                        sheet->custom_rules[i].order >> 8);
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        STYLE_NOTE_USER(sheet->transition_rules[i].origin,
                        sheet->transition_rules[i].order >> 8);
#undef STYLE_NOTE_USER
    return first;
}

static uint64_t stylesheet_head_fixed_signature(const Stylesheet *sheet);
static uint64_t stylesheet_parse_context_with_text_count(
    const Stylesheet *sheet, size_t generated_text_count);

bool stylesheet_append_sources_tracked(
    Stylesheet *sheet, StylesheetSourceAppender append, void *opaque,
    size_t after_source, StylesheetAppendResult *result)
{
    if (result == NULL) return false;
    memset(result, 0, sizeof(*result));
    if (sheet == NULL || sheet->budget == NULL || append == NULL) return false;
    size_t old_count = sheet->count;
    size_t old_sources = sheet->style_source_count;
    unsigned old_adopted_end = sheet->scopes.adopted_rule_order_end;
    size_t old_adopted_sources = sheet->scopes.adopted_source_count;
    if (old_count > UINT16_MAX || after_source > old_sources) return false;
    unsigned *old_orders = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*old_orders));
    bool old_identity_valid = old_count == 0 || old_orders != NULL;
    for (size_t i = 0; i < old_count; i++) {
        if (!old_identity_valid) break;
        if (sheet->rules[i].order > (UINT_MAX - 1u) / 2u) {
            old_identity_valid = false;
            break;
        }
        old_orders[i] = sheet->rules[i].order * 2u
            + (sheet->rules[i].important ? 1u : 0u);
    }
    size_t old_generated_text = sheet->generated_text_count;
    size_t old_transitions = sheet->transition_rule_count;
    uint64_t signature_before = stylesheet_parse_context_signature(sheet);
    uint64_t fixed_before = stylesheet_head_fixed_signature(sheet);
    unsigned tail_start = sheet->next_order;
    bool ok = append(sheet, opaque);
    if (!ok) {
        budget_free(sheet->budget, old_orders);
        return false;
    }
    result->old_count = old_count;
    result->context_changed =
        stylesheet_parse_context_signature(sheet) != signature_before;
    /* Old generated text IDs and their strings are append-only. A new
       string affects the source-order compilation key but can't change an
       existing computed value. All other context differences stay wide. */
    result->local_context = !result->context_changed
        || (sheet->generated_text_count > old_generated_text
            && stylesheet_parse_context_with_text_count(sheet, old_generated_text)
                 == signature_before);
    /* Keyframes are among the transition rules, with no rule of their own. */
    result->cascade_unchanged = sheet->count == old_count
        && sheet->transition_rule_count == old_transitions
        && !result->context_changed
        && stylesheet_head_fixed_signature(sheet) == fixed_before;
    /* A selector's normal and important declarations share `order`. Their
       pair (order, importance) survives the cascade re-sort. The appended
       rules were numbered after every existing rule; move them to their
       document position by shifting the
       later rules up, then re-sort. Both the selector program and the rule
       index key on rule positions or orders, so they rebuild lazily. */
    unsigned appended_orders = sheet->next_order - tail_start;
    unsigned boundary = after_source < old_sources
        ? sheet->style_source_first_order[after_source] : tail_start;
    /* An adopted source owns the orders from its first one up to the next
       source's, the last one up to adopted_rule_order_end. A rebuild adds
       the user stylesheet after the adopted sheets; numbered after the
       user rules, a sheet adopted since would take them in, and they
       would reach only its shadow trees. It goes in front of them. */
    if (boundary == tail_start
        && sheet->scopes.adopted_source_count > old_adopted_sources)
        boundary = stylesheet_trailing_user_order(sheet, tail_start);
    bool shifted = boundary != tail_start && appended_orders != 0;
    if (shifted) {
        sheet->rewrite_epoch++;
        for (size_t j = 0; j < sheet->count; j++) {
            sheet->rules[j].order = stylesheet_inserted_rule_order(
                sheet->rules[j].order, tail_start, boundary, appended_orders);
        }
        /* Custom/retained declarations and rollback masks share source-order
           identity with ordinary rules. Index invalidation alone cannot
           repair their cascade precedence after a non-tail insertion. */
        for (size_t j = 0; j < sheet->custom_rule_count; j++) {
            /* Retained rules pack declaration order in the low eight bits. */
            unsigned packed = sheet->custom_rules[j].order;
            unsigned order = stylesheet_inserted_rule_order(
                packed >> 8, tail_start, boundary, appended_orders);
            sheet->custom_rules[j].order =
                (order <= (UINT_MAX >> 8) ? order << 8
                                         : UINT_MAX - UINT8_MAX)
                | (packed & UINT8_MAX);
        }
        for (size_t j = 0; j < sheet->transition_rule_count; j++) {
            unsigned packed = sheet->transition_rules[j].order;
            unsigned order = stylesheet_inserted_rule_order(
                packed >> 8, tail_start, boundary, appended_orders);
            sheet->transition_rules[j].order =
                (order <= (UINT_MAX >> 8) ? order << 8
                                         : UINT_MAX - UINT8_MAX)
                | (packed & UINT8_MAX);
        }
        for (size_t j = 0; j < sheet->revert_rule_mask_count; j++) {
            sheet->revert_rule_masks[j].order = stylesheet_inserted_rule_order(
                sheet->revert_rule_masks[j].order, tail_start, boundary,
                appended_orders);
        }
        /* Shadow-tree style ranges move with their rules; a range never
           straddles the boundary, so its ends map with it. Re-sort after. */
        for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
            StyleShadowScope *scope = &sheet->scopes.shadow_scopes[j];
            unsigned last = stylesheet_inserted_rule_order(
                scope->end - 1u, tail_start, boundary, appended_orders);
            scope->begin = stylesheet_inserted_rule_order(
                scope->begin, tail_start, boundary, appended_orders);
            scope->end = last + 1u;
        }
        for (size_t j = 1; j < sheet->scopes.shadow_scope_count; j++) {
            StyleShadowScope moving = sheet->scopes.shadow_scopes[j];
            size_t k = j;
            while (k > 0 && sheet->scopes.shadow_scopes[k - 1u].begin > moving.begin) {
                sheet->scopes.shadow_scopes[k] = sheet->scopes.shadow_scopes[k - 1u];
                k--;
            }
            sheet->scopes.shadow_scopes[k] = moving;
        }
        if (sheet->revert_rule_mask_count > 1) {
            qsort(sheet->revert_rule_masks, sheet->revert_rule_mask_count,
                  sizeof(*sheet->revert_rule_masks),
                  stylesheet_compare_revert_order);
        }
        stylesheet_drop_selector_program(sheet);
        /* The appended sheet's compiled fragment seeded its rules under
           their tail orders, which now name other rules. */
        stylesheet_drop_selector_fragment_seeds(sheet);
        stylesheet_drop_rule_index(sheet);
        stylesheet_drop_custom_rule_index(sheet);
        stylesheet_finalize_rule_order(sheet);
    }
    /* The adopted range ends with the last adopted source's rules, in front
       of the user rules. stylesheet_add_adopted_sheet ended it at the tail;
       an appended adopted source ends at its boundary plus what it parsed,
       even when it parsed nothing and no rule moved. */
    if (shifted || sheet->scopes.adopted_source_count > old_adopted_sources) {
        unsigned end = old_adopted_end;
        if (shifted && end != 0)
            end = stylesheet_inserted_rule_order(
                end - 1u, tail_start, boundary, appended_orders) + 1u;
        if (sheet->scopes.adopted_source_count > old_adopted_sources
            && boundary + appended_orders > end)
            end = boundary + appended_orders;
        sheet->scopes.adopted_rule_order_end = end;
    }
    /* Keep the source list in document order, with first orders matching
       the moved rules. A source that parsed no rule (an empty block, a
       sheet whose fetch failed) still takes its place: it is a boundary.
       A bounded-out sheet records no new source, but the ones it holds
       still bound later insertions. Which sources move follows their
       place in the list, not their first orders: an empty source in front
       of the insertion shares the boundary's order and stays in front,
       and one at the user rules (only an empty source starts there) moves
       down to the boundary. In front of an empty last source no rule
       moves, yet the list does. */
    if (boundary != tail_start || after_source < old_sources) {
        for (size_t s = 0; s < sheet->style_source_count; s++) {
            unsigned order = sheet->style_source_first_order[s];
            if (s >= old_sources) {
                sheet->style_source_first_order[s] =
                    order - tail_start + boundary;
            } else if (s >= after_source) {
                sheet->style_source_first_order[s] = order + appended_orders;
            } else if (order > boundary) {
                sheet->style_source_first_order[s] = boundary;
            }
        }
        size_t new_sources = sheet->style_source_count - old_sources;
        if (new_sources != 0 && after_source < old_sources) {
            const lxb_dom_node_t *nodes[STYLE_SOURCE_NODE_LIMIT];
            unsigned firsts[STYLE_SOURCE_NODE_LIMIT];
            uint32_t revisions[STYLE_SOURCE_NODE_LIMIT];
            uint8_t plain[STYLE_SOURCE_NODE_LIMIT];
            memcpy(nodes, sheet->style_source_nodes, sizeof(nodes));
            memcpy(firsts, sheet->style_source_first_order, sizeof(firsts));
            memcpy(revisions, sheet->style_source_revisions, sizeof(revisions));
            memcpy(plain, sheet->style_source_plain, sizeof(plain));
            size_t at = 0;
#define STYLE_SOURCE_MOVE(s) do { \
                sheet->style_source_nodes[at] = nodes[s]; \
                sheet->style_source_first_order[at] = firsts[s]; \
                sheet->style_source_revisions[at] = revisions[s]; \
                sheet->style_source_plain[at] = plain[s]; \
            } while (0)
            for (size_t s = 0; s < after_source; s++, at++)
                STYLE_SOURCE_MOVE(s);
            for (size_t s = old_sources; s < old_sources + new_sources; s++, at++)
                STYLE_SOURCE_MOVE(s);
            for (size_t s = after_source; s < old_sources; s++, at++)
                STYLE_SOURCE_MOVE(s);
#undef STYLE_SOURCE_MOVE
        }
    }
    size_t order_span = (size_t) sheet->next_order;
    bool identity_span_valid = order_span <= (SIZE_MAX / 2u) - 1u
        && sheet->next_order <= (UINT_MAX - 1u) / 2u;
    order_span = identity_span_valid ? (order_span + 1u) * 2u : 0;
    uint16_t *by_order = old_identity_valid && identity_span_valid
        && order_span <= SIZE_MAX / sizeof(*by_order)
        && sheet->count <= UINT16_MAX
        ? budget_malloc(sheet->budget, order_span * sizeof(*by_order)) : NULL;
    uint8_t *old_present = by_order == NULL ? NULL
        : budget_calloc(sheet->budget, order_span, sizeof(*old_present));
    if (by_order == NULL || old_present == NULL) {
        budget_free(sheet->budget, by_order);
        budget_free(sheet->budget, old_present);
        budget_free(sheet->budget, old_orders);
        result->appended_bounded_out = true;
        return true;
    }
    memset(by_order, 0xff, order_span * sizeof(*by_order));
    bool remap_valid = true;
    for (size_t j = 0; j < sheet->count; j++) {
        if (sheet->rules[j].order > (UINT_MAX - 1u) / 2u) {
            remap_valid = false;
            break;
        }
        size_t key = (size_t) sheet->rules[j].order * 2u
            + (sheet->rules[j].important ? 1u : 0u);
        if (key >= order_span || by_order[key] != UINT16_MAX) {
            remap_valid = false;
            break;
        }
        by_order[key] = (uint16_t) j;
    }
    uint16_t *remap = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*remap));
    if (old_count != 0 && remap == NULL) remap_valid = false;
    for (size_t i = 0; remap_valid && i < old_count; i++) {
        unsigned order = old_orders[i] / 2u;
        unsigned important = old_orders[i] & 1u;
        if (shifted && order != UINT_MAX && order >= boundary) {
            if (appended_orders > (UINT_MAX - 1u) / 2u - order) {
                remap_valid = false;
                break;
            }
            order += appended_orders;
        }
        size_t key = (size_t) order * 2u + important;
        if (key >= order_span || by_order[key] == UINT16_MAX) {
            remap_valid = false;
            break;
        }
        remap[i] = by_order[key];
        old_present[key] = 1;
    }
    if (remap_valid) {
        /* Every prior rule mapped, so the new rules are exactly the
           remainder; the module sheets a page inserts late can carry a
           few hundred of them. */
        size_t appended_capacity = sheet->count - old_count;
        result->appended = appended_capacity == 0 ? NULL
            : budget_malloc(sheet->budget,
                            appended_capacity * sizeof(*result->appended));
        if (appended_capacity != 0 && result->appended == NULL) {
            result->appended_bounded_out = true;
        }
        for (size_t j = 0; !result->appended_bounded_out && j < sheet->count;
             j++) {
            size_t key = (size_t) sheet->rules[j].order * 2u
                + (sheet->rules[j].important ? 1u : 0u);
            if (key < order_span && old_present[key]) continue;
            if (result->appended_count == appended_capacity) {
                result->appended_bounded_out = true;
                break;
            }
            result->appended[result->appended_count++] = (uint32_t) j;
        }
        result->remap = remap;
    } else {
        budget_free(sheet->budget, remap);
        result->appended_bounded_out = true;
    }
    budget_free(sheet->budget, by_order);
    budget_free(sheet->budget, old_present);
    budget_free(sheet->budget, old_orders);
    return true;
}

/* The cascade-order spans of the sources being removed, ascending and
   disjoint, and what they take out of the order space below a point. */
typedef struct {
    /* One more than the sources: the user rules may split a span. */
    unsigned begin[STYLE_SOURCE_NODE_LIMIT + 1u];
    unsigned end[STYLE_SOURCE_NODE_LIMIT + 1u];
    unsigned below[STYLE_SOURCE_NODE_LIMIT + 1u];
    size_t count;
} StyleRemovedOrders;

/* The order `order` takes once the spans are gone, or UINT_MAX when one of
   them holds it. */
static unsigned style_removed_order_map(const StyleRemovedOrders *removed,
                                        unsigned order)
{
    size_t low = 0, high = removed->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (removed->end[middle] <= order) low = middle + 1u;
        else high = middle;
    }
    if (low < removed->count && order >= removed->begin[low]) return UINT_MAX;
    unsigned taken = low == 0 ? 0
        : removed->below[low - 1u] + (removed->end[low - 1u]
                                      - removed->begin[low - 1u]);
    return order - taken;
}

/* A packed order (declaration order in the low eight bits): UINT_MAX when
   removed. Saturated packs are refused before anything moves. */
static unsigned style_removed_packed_map(const StyleRemovedOrders *removed,
                                         unsigned packed)
{
    unsigned order = style_removed_order_map(removed, packed >> 8);
    return order == UINT_MAX ? UINT_MAX
        : (order << 8) | (packed & UINT8_MAX);
}

/* Gives each :root variable a removed rule declared the value of the last
   :root declaration that stays, or drops it: the table a build without the
   removed rules collects. Run before the custom rules are compacted. */
static void style_restore_root_variables(Stylesheet *sheet,
                                         const StyleRemovedOrders *removed)
{
    static const char root[] = ":root";
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *gone = &sheet->custom_rules[i];
        if (gone->selector_length != sizeof(root) - 1u
            || memcmp(gone->selector, root, sizeof(root) - 1u) != 0
            || style_removed_packed_map(removed, gone->order) != UINT_MAX)
            continue;
        size_t at = 0;
        while (at < sheet->variable_count
               && (sheet->variables[at].name_length != gone->name_length
                   || memcmp(sheet->variables[at].name, gone->name,
                             gone->name_length) != 0)) at++;
        if (at == sheet->variable_count) continue;
        const StyleCustomRule *last = NULL;
        for (size_t j = 0; j < sheet->custom_rule_count; j++) {
            const StyleCustomRule *rule = &sheet->custom_rules[j];
            if (rule->selector_length == sizeof(root) - 1u
                && rule->name_length == gone->name_length
                && (last == NULL || rule->order > last->order)
                && memcmp(rule->name, gone->name, gone->name_length) == 0
                && memcmp(rule->selector, root, sizeof(root) - 1u) == 0
                && style_removed_packed_map(removed, rule->order) != UINT_MAX)
                last = rule;
        }
        if (last == NULL) {
            sheet->variable_count--;
            memmove(&sheet->variables[at], &sheet->variables[at + 1u],
                    (sheet->variable_count - at) * sizeof(sheet->variables[0]));
            continue;
        }
        sheet->variables[at] = (StyleVariable) {
            .name = last->name,
            .value = last->value,
            .value_length = (uint16_t) strlen(last->value),
            .name_length = last->name_length
        };
    }
}

/* The orders from the first user rule to past the last, both 0 without
   one. False when an author rule lies between them. */
static bool stylesheet_user_order_range(const Stylesheet *sheet,
                                        unsigned *begin, unsigned *end)
{
    *begin = UINT_MAX;
    *end = 0;
    for (unsigned pass = 0; pass < 2u; pass++) {
#define STYLE_NOTE_ORDER(origin_value, order_value) do { \
            unsigned noted = (order_value); \
            if (noted == UINT_MAX) break; \
            if (pass != 0) { \
                if ((origin_value) == 0 && noted > *begin && noted < *end) \
                    return false; \
            } else if ((origin_value) != 0) { \
                if (noted < *begin) *begin = noted; \
                if (noted >= *end) *end = noted + 1u; \
            } \
        } while (0)
        for (size_t i = 0; i < sheet->count; i++)
            STYLE_NOTE_ORDER(sheet->rules[i].origin, sheet->rules[i].order);
        for (size_t i = 0; i < sheet->custom_rule_count; i++)
            STYLE_NOTE_ORDER(sheet->custom_rules[i].origin,
                             sheet->custom_rules[i].order >> 8);
        for (size_t i = 0; i < sheet->transition_rule_count; i++)
            STYLE_NOTE_ORDER(sheet->transition_rules[i].origin,
                             sheet->transition_rules[i].order >> 8);
#undef STYLE_NOTE_ORDER
        if (*end == 0) *begin = 0;
    }
    return true;
}

static void style_removed_orders_add(StyleRemovedOrders *removed,
                                     unsigned begin, unsigned end,
                                     unsigned *total)
{
    if (begin >= end) return;
    removed->begin[removed->count] = begin;
    removed->end[removed->count] = end;
    removed->below[removed->count] = *total;
    removed->count++;
    *total += end - begin;
}

bool stylesheet_remove_sources_tracked(
    Stylesheet *sheet, const lxb_dom_node_t *const *nodes, size_t count,
    StylesheetAppendResult *result, bool *affects_discovery)
{
    if (result == NULL || affects_discovery == NULL) return false;
    memset(result, 0, sizeof(*result));
    *affects_discovery = false;
    if (sheet == NULL || sheet->budget == NULL || (nodes == NULL && count != 0)
        || sheet->style_sources_bounded_out || sheet->rule_batch_active)
        return false;
    size_t held = sheet->scopes.adopted_source_count;
    size_t sources = sheet->style_source_count;
    if (count == 0 || held > DOCUMENT_ADOPTED_TIER_LIMIT || held > sources
        || count > sources || sheet->count > UINT16_MAX
        || sheet->next_order > (UINT_MAX >> 8)
        || sheet->scopes.adopted_rule_order_end > sheet->next_order)
        return false;
    size_t base = sources - held;
    const unsigned *first = sheet->style_source_first_order;
    bool gone[STYLE_SOURCE_NODE_LIMIT] = {false};
    size_t gone_adopted = 0;
    bool tables_gone = false;
    for (size_t i = 0; i < count; i++) {
        bool found = false;
        for (size_t k = 0; k < sources; k++) {
            if (sheet->style_source_nodes[k] != nodes[i] || gone[k]) continue;
            if (k < base && sheet->style_source_plain[k]
                                == STYLE_SOURCE_BOUND) return false;
            gone[k] = found = true;
            if (k >= base) gone_adopted++;
            else if (sheet->style_source_plain[k]
                         == STYLE_SOURCE_TABLES_LAST) tables_gone = true;
            if (nodes[i] != NULL) break;
        }
        if (!found) return false;
    }
    /* Rules a ceiling dropped would fit once others leave. */
    bool document_gone = memchr(gone, true, base) != NULL;
    if (document_gone && sheet->large_source_rules_dropped)
        return false;
    /* Each source's rules are the span up to the next source's first
       order, or the end of the adopted tail or of the sheet. The user
       rules inside one stay: they follow the sources the sheet was built
       with, and a source appended since follows them. */
    StyleRemovedOrders removed = {0};
    unsigned total = 0, user_begin = 0, user_end = 0;
    if (!stylesheet_user_order_range(sheet, &user_begin, &user_end))
        return false;
    for (size_t k = 0; k < sources; k++) {
        if (!gone[k]) continue;
        unsigned end = k + 1u < sources ? first[k + 1u]
            : held != 0 ? sheet->scopes.adopted_rule_order_end
            : sheet->next_order;
        if (first[k] > end) return false;
        if (user_begin >= first[k] && user_end <= end && user_end != 0) {
            style_removed_orders_add(&removed, first[k], user_begin, &total);
            style_removed_orders_add(&removed, user_end, end, &total);
        } else if (user_end > first[k] && user_begin < end) {
            return false;
        } else {
            style_removed_orders_add(&removed, first[k], end, &total);
        }
    }
    /* A shadow tree's <style> range leaves with its rules; it never holds
       part of another source's. */
    for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
        const StyleShadowScope *scope = &sheet->scopes.shadow_scopes[j];
        if (scope->end > scope->begin
            && (style_removed_order_map(&removed, scope->begin) == UINT_MAX)
                != (style_removed_order_map(&removed, scope->end - 1u)
                        == UINT_MAX)) return false;
    }
    size_t old_count = sheet->count;
    uint16_t *remap = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*remap));
    if (old_count != 0 && remap == NULL) return false;
    /* Removed rules that hid an element or gave it an image: what they
       leave visible may need image discovery, as an appended rule's may. */
    size_t gone_rules = 0;
    for (size_t i = 0; i < old_count; i++) {
        if (sheet->rules[i].order != UINT_MAX
            && style_removed_order_map(&removed, sheet->rules[i].order)
                   == UINT_MAX) remap[gone_rules++] = (uint16_t) i;
    }
    if (gone_rules != 0) {
        uint32_t *indices = budget_malloc(sheet->budget,
                                          gone_rules * sizeof(*indices));
        for (size_t i = 0; indices != NULL && i < gone_rules; i++)
            indices[i] = remap[i];
        *affects_discovery = indices == NULL
            || stylesheet_rules_affect_discovery(sheet, indices, gone_rules);
        budget_free(sheet->budget, indices);
    }
    /* Removal keeps the relative cascade order of every surviving rule, so
       the sorted array stays sorted as it is compacted. */
    size_t kept = 0;
    for (size_t i = 0; i < old_count; i++) {
        StyleRule rule = sheet->rules[i];
        unsigned order = rule.order == UINT_MAX ? UINT_MAX
            : style_removed_order_map(&removed, rule.order);
        if (rule.order != UINT_MAX && order == UINT_MAX) {
            remap[i] = UINT16_MAX;
            if (rule.important && sheet->important_rule_count != 0)
                sheet->important_rule_count--;
            continue;
        }
        rule.order = order;
        remap[i] = (uint16_t) kept;
        sheet->rules[kept++] = rule;
    }
    sheet->count = kept;
    style_restore_root_variables(sheet, &removed);
    size_t custom_kept = 0;
    for (size_t j = 0; j < sheet->custom_rule_count; j++) {
        unsigned packed = style_removed_packed_map(
            &removed, sheet->custom_rules[j].order);
        if (packed == UINT_MAX) continue;
        StyleCustomRule rule = sheet->custom_rules[j];
        rule.order = packed;
        sheet->custom_rules[custom_kept++] = rule;
    }
    sheet->custom_rule_count = custom_kept;
    size_t transition_kept = 0;
    for (size_t j = 0; j < sheet->transition_rule_count; j++) {
        unsigned packed = style_removed_packed_map(
            &removed, sheet->transition_rules[j].order);
        if (packed == UINT_MAX) continue;
        StyleTransitionRule rule = sheet->transition_rules[j];
        rule.order = packed;
        sheet->transition_rules[transition_kept++] = rule;
    }
    sheet->transition_rule_count = transition_kept;
    sheet->animation_rules_linked = false;
    stylesheet_note_keyframes(sheet);
    size_t revert_kept = 0;
    for (size_t j = 0; j < sheet->revert_rule_mask_count; j++) {
        unsigned order = style_removed_order_map(
            &removed, sheet->revert_rule_masks[j].order);
        if (order == UINT_MAX) continue;
        StyleRevertRuleMask mask = sheet->revert_rule_masks[j];
        mask.order = order;
        sheet->revert_rule_masks[revert_kept++] = mask;
    }
    sheet->revert_rule_mask_count = revert_kept;
    size_t scopes_kept = 0;
    for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
        StyleShadowScope scope = sheet->scopes.shadow_scopes[j];
        if (scope.end > scope.begin) {
            unsigned last = style_removed_order_map(&removed, scope.end - 1u);
            if (last == UINT_MAX) continue;
            scope.begin = style_removed_order_map(&removed, scope.begin);
            scope.end = last + 1u;
        }
        sheet->scopes.shadow_scopes[scopes_kept++] = scope;
    }
    sheet->scopes.shadow_scope_count = (uint16_t) scopes_kept;
    /* The source table loses the removed entries; the survivors' first
       orders close the gaps. */
    size_t at = 0;
    for (size_t k = 0; k < sources; k++) {
        if (gone[k]) continue;
        /* An empty survivor may share its first order with the start of a
           removed span after it: only spans that end at or below it move
           it down. */
        unsigned begin = first[k];
        unsigned taken = 0;
        for (size_t r = 0; r < removed.count && removed.end[r] <= begin; r++)
            taken += removed.end[r] - removed.begin[r];
        sheet->style_source_nodes[at] = sheet->style_source_nodes[k];
        sheet->style_source_first_order[at] = begin - taken;
        sheet->style_source_revisions[at] = sheet->style_source_revisions[k];
        sheet->style_source_plain[at] = sheet->style_source_plain[k];
        at++;
    }
    sheet->style_source_count = at;
    if (tables_gone) stylesheet_undo_source_tables(sheet);
    sheet->scopes.adopted_source_count = (uint8_t) (held - gone_adopted);
    if (held != 0) sheet->scopes.adopted_rule_order_end -= total;
    /* The orders before the adopted tail moved: a head mark no longer
       describes a prefix of the sheet. */
    if (document_gone) sheet->rewrite_epoch++;
    sheet->next_order -= total;
    /* Every rule-position and order keyed accelerator rebuilds lazily; the
       generation tells the order- and count-keyed caches the set moved. */
    sheet->build_generation = stylesheet_next_generation();
    stylesheet_drop_selector_program(sheet);
    stylesheet_drop_selector_fragment_seeds(sheet);
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
    stylesheet_finalize_rule_order(sheet);
    result->old_count = old_count;
    result->remap = remap;
    return true;
}

bool stylesheet_append_style_elements(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    if (sheet == NULL || sheet->budget == NULL
        || (elements == NULL && count != 0)) return false;
    if (count == 0) return true;
    sheet->build_generation = stylesheet_next_generation();
    StyleElementsInput input = {elements, count, content_security_policy};
    return stylesheet_run_parse_transaction(sheet, NULL, NULL,
        sheet->current_origin, true, NULL, stylesheet_parse_elements_body,
        &input);
}

bool stylesheet_add_style_element(
    Stylesheet *sheet, lxb_dom_node_t *element,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    lxb_dom_node_t *elements[] = {element};
    return stylesheet_append_style_elements(
        sheet, elements, 1, content_security_policy);
}

/* Parses one adopted sheet from its text, or replays the parsed form the
   document cached at this revision, and caches what a fresh parse built. A
   replay is the parse it stands for: the IR re-derives every declaration
   against this sheet's intern tables, and the selector fragment is
   verified against the rules it seeds (a miss changes nothing). */
static bool stylesheet_parse_adopted_sheet_text(
    Stylesheet *sheet, const PocDocument *document, lxb_dom_node_t *node,
    uint32_t revision, const char *css, size_t length);

static bool stylesheet_parse_adopted_sheet(Stylesheet *sheet,
                                           const PocDocument *document,
                                           lxb_dom_node_t *node,
                                           uint32_t revision)
{
    size_t length = 0;
    const char *css = document_cssom_sheet_text(node, &length);
    for (lxb_dom_node_t *child = css == NULL ? node->first_child : NULL; child != NULL;
         child = child->next) {
        /* The bridge keeps a constructed sheet's text in one node. */
        if (css != NULL) return stylesheet_add_style_element(sheet, node, NULL);
        css = document_text_data(child, &length);
    }
    stylesheet_note_style_source(sheet, node);
    if (css == NULL || length == 0) return true;
    /* A constructed sheet may hold :host/::slotted() rules: whether they
       apply is settled per adopting root (style_shadow_scope_admits). */
    sheet->parsing_scoped_source = true;
    bool parsed_ok = stylesheet_parse_adopted_sheet_text(
        sheet, document, node, revision, css, length);
    sheet->parsing_scoped_source = false;
    return parsed_ok;
}

static bool stylesheet_parse_adopted_sheet_text(
    Stylesheet *sheet, const PocDocument *document, lxb_dom_node_t *node,
    uint32_t revision, const char *css, size_t length)
{
    size_t rules_before = sheet->count;
    const unsigned char *ir = NULL, *fragment = NULL;
    size_t ir_bytes = 0, fragment_bytes = 0;
    bool cached = document_constructed_sheet_cache(
        document, node, revision, &ir, &ir_bytes, &fragment, &fragment_bytes);
    StyleParsedIrApplyResult replayed = STYLE_PARSED_IR_REJECTED;
    if (ir != NULL) {
        replayed = stylesheet_add_parsed_ir_from_context(
            sheet, ir, ir_bytes, NULL, NULL, NULL, NULL);
        if (replayed == STYLE_PARSED_IR_FAILED) return false;
    }
    unsigned char *new_ir = NULL;
    size_t new_ir_bytes = 0;
    /* A sheet parsed once (the common case) keeps no cache; one parsed
       again is likely to be parsed again, and keeps its form. */
    bool keep = cached || document_constructed_sheet_note_parse(
        document, node, revision);
    if (replayed != STYLE_PARSED_IR_APPLIED) {
        bool parsed = ir == NULL && keep
            ? stylesheet_capture_ir(sheet, css, length, NULL, NULL, NULL,
                                    true, &new_ir, &new_ir_bytes)
            : stylesheet_add_css_from_context(
                  sheet, css, length, NULL, NULL, NULL);
        if (!parsed) {
            budget_free(sheet->budget, new_ir);
            return false;
        }
    }
    size_t rules_after = sheet->count;
    if (rules_after <= rules_before || !keep) {
        budget_free(sheet->budget, new_ir);
        return true;
    }
    if (fragment != NULL
        && stylesheet_compiled_fragment_apply(
               sheet, rules_before, rules_after, fragment, fragment_bytes)
           != 0) {
        budget_free(sheet->budget, new_ir);
        return true;
    }
    unsigned char *new_fragment = NULL;
    size_t new_fragment_bytes = 0;
    if (stylesheet_compiled_fragment_build(
            sheet, rules_before, rules_after, &new_fragment,
            &new_fragment_bytes))
        (void) stylesheet_compiled_fragment_apply(
            sheet, rules_before, rules_after, new_fragment,
            new_fragment_bytes);
    /* Keep what was rebuilt, beside the half that still matched. */
    (void) document_constructed_sheet_cache_store(
        document, node, revision,
        new_ir != NULL ? new_ir : (cached ? ir : NULL),
        new_ir != NULL ? new_ir_bytes : (cached ? ir_bytes : 0),
        new_fragment, new_fragment_bytes);
    budget_free(sheet->budget, new_ir);
    budget_free(sheet->budget, new_fragment);
    return true;
}

bool stylesheet_add_adopted_sheet(Stylesheet *sheet,
                                  const PocDocument *document,
                                  lxb_dom_node_t *node, uint32_t revision)
{
    if (sheet == NULL || node == NULL) return false;
    bool known = stylesheet_style_source_known(sheet, node);
    /* A constructed source cannot be parsed without an order boundary:
       untracked rules would have source bit zero and escape confinement.
       Decline the optional source before parsing, without invalidating
       the boundaries of adopted sources that already fit. */
    if (!known && (sheet->style_sources_bounded_out
                   || sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT))
        return true;
    /* The parsed rules must stay contiguous for the selector fragment
       until it is applied: parse inside a rule batch (the caller's when
       one is open). */
    bool own_batch = !sheet->rule_batch_active
        && stylesheet_begin_rule_batch(sheet);
    bool parsed = stylesheet_parse_adopted_sheet(sheet, document,
                                                       node, revision);
    if (own_batch && !stylesheet_end_rule_batch(sheet)) parsed = false;
    if (!parsed) return false;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] != node) continue;
        sheet->style_source_revisions[i] = revision;
        sheet->style_source_plain[i] = stylesheet_constructed_sheet_plain(node);
        break;
    }
    if (!known && stylesheet_style_source_known(sheet, node)
        && sheet->scopes.adopted_source_count < UINT8_MAX) {
        sheet->scopes.adopted_source_count++;
        sheet->scopes.adopted_rule_order_end = sheet->next_order;
        sheet->scopes.adopted_sources_signature = document_adopted_tier_hash(
            sheet->scopes.adopted_sources_signature, node, revision);
    }
    return true;
}

bool stylesheet_add_adopted_sheets(Stylesheet *sheet,
                                   const PocDocument *document)
{
    lxb_dom_node_t *nodes[DOCUMENT_ADOPTED_TIER_LIMIT];
    uint32_t revisions[DOCUMENT_ADOPTED_TIER_LIMIT];
    size_t count = document_adopted_sheets_active(
        document, nodes, revisions, DOCUMENT_ADOPTED_TIER_LIMIT);
    /* Past the bound the tier is applied up to it. */
    if (count == SIZE_MAX) count = DOCUMENT_ADOPTED_TIER_LIMIT;
    for (size_t i = 0; i < count; i++) {
        if (!stylesheet_add_adopted_sheet(sheet, document, nodes[i],
                                          revisions[i]))
            return false;
    }
    /* Scope metadata is optional: a refusal suppresses confined sources
       rather than retiring the page's entire stylesheet. */
    (void) stylesheet_set_adopted_scopes(sheet, document, NULL, 0, NULL, NULL);
    return true;
}

#define stylesheet_signature_bytes fnv1a64

static uint64_t stylesheet_signature_container_queries(
    uint64_t hash, const Stylesheet *sheet)
{
    const StyleConditionalQueries *queries = sheet->conditional_queries;
    uint8_t count = queries == NULL ? 0 : queries->query_count;
    hash = stylesheet_signature_bytes(hash, &count, sizeof(count));
    for (size_t i = 0; i < count; i++) {
        const StyleContainerQuery *query = &queries->queries[i];
        hash = stylesheet_signature_bytes(hash, &query->parent, 1u);
        hash = stylesheet_signature_bytes(hash, query->name,
                                          query->name_length + 1u);
        hash = stylesheet_signature_bytes(hash, query->condition,
                                          query->condition_length + 1u);
    }
    return hash;
}

static uint64_t stylesheet_parse_context_with_text_count(
    const Stylesheet *sheet, size_t generated_text_count)
{
    if (sheet == NULL) return 0;
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = stylesheet_signature_bytes(
        hash, &sheet->variable_count, sizeof(sheet->variable_count));
    for (size_t i = 0; i < sheet->variable_count; i++) {
        const StyleVariable *variable = &sheet->variables[i];
        hash = stylesheet_signature_bytes(
            hash, variable->name, variable->name_length + 1u);
        hash = stylesheet_signature_bytes(
            hash, variable->value, variable->value_length + 1u);
    }
    /* Registered initial values answer var() lookups without an element. */
    hash = stylesheet_signature_bytes(
        hash, &sheet->registered_property_count,
        sizeof(sheet->registered_property_count));
    for (size_t i = 0; i < sheet->registered_property_count; i++) {
        const StyleRegisteredProperty *property =
            &sheet->registered_properties[i];
        hash = stylesheet_signature_bytes(
            hash, property->name, property->name_length + 1u);
        uint8_t flags = (property->inherits ? 1u : 0u)
            | (property->length_syntax ? 2u : 0u)
            | (property->registered_by_api ? 4u : 0u);
        hash = stylesheet_signature_bytes(hash, &flags, sizeof(flags));
        if (property->initial_value != NULL) {
            hash = stylesheet_signature_bytes(
                hash, property->initial_value,
                property->initial_length + 1u);
        }
    }
    hash = stylesheet_signature_bytes(
        hash, &sheet->layer_count, sizeof(sheet->layer_count));
    for (size_t i = 0; i < sheet->layer_count; i++) {
        const StyleLayer *layer = &sheet->layers[i];
        hash = stylesheet_signature_bytes(
            hash, layer->name, layer->name == NULL ? 0 : layer->name_length);
        hash = stylesheet_signature_bytes(
            hash, &layer->parent, sizeof(layer->parent));
    }
    /* These intern pools have hard structural caps.  A suffix which consumes
       a slot before an already-compiled external sheet would change which
       later declarations survive a clean document-order rebuild even when
       the suffix adds no global variables. */
    hash = stylesheet_signature_bytes(
        hash, &sheet->image_url_count, sizeof(sheet->image_url_count));
    hash = stylesheet_signature_bytes(
        hash, &generated_text_count, sizeof(generated_text_count));
    uint8_t grid_area_name_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->name_count;
    uint8_t grid_area_template_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->template_count;
    uint16_t grid_track_template_count =
        sheet->grid_tracks == NULL ? 0 : (uint16_t) sheet->grid_tracks->count;
    uint8_t grid_line_name_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->line_name_count;
    hash = stylesheet_signature_bytes(
        hash, &grid_area_name_count, sizeof(grid_area_name_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_area_template_count, sizeof(grid_area_template_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_track_template_count,
        sizeof(grid_track_template_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_line_name_count, sizeof(grid_line_name_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->border_color_set_count,
        sizeof(sheet->border_color_set_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->math_program_count, sizeof(sheet->math_program_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->math_instruction_count,
        sizeof(sheet->math_instruction_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->custom_rule_count, sizeof(sheet->custom_rule_count));
    hash = stylesheet_signature_container_queries(hash, sheet);
    size_t image_source_count =
        sheet->image_sources == NULL ? 0 : sheet->image_sources->count;
    hash = stylesheet_signature_bytes(
        hash, &image_source_count, sizeof(image_source_count));
    size_t family_count =
        sheet->web_fonts == NULL ? 0 : sheet->web_fonts->family_count;
    hash = stylesheet_signature_bytes(
        hash, &family_count, sizeof(family_count));
    if (sheet->web_fonts != NULL) {
        for (size_t i = 0; i < sheet->web_fonts->local_count; i++) {
            const StyleLocalFont *local = &sheet->web_fonts->locals[i];
            hash = stylesheet_signature_bytes(
                hash, local->name, strlen(local->name) + 1u);
            hash = stylesheet_signature_bytes(
                hash, &local->family, sizeof(local->family));
        }
        for (const StyleWaitingFontFace *face = sheet->web_fonts->waiting;
             face != NULL; face = face->next)
            hash = stylesheet_signature_bytes(
                hash, face->name, strlen(face->name) + 1u);
        for (size_t i = 0; i < family_count; i++) {
            const StyleWebFontFamily *family =
                &sheet->web_fonts->families[i];
            hash = stylesheet_signature_bytes(
                hash, family->name, strlen(family->name) + 1u);
            hash = stylesheet_signature_bytes(
                hash, &family->regular.source_count,
                sizeof(family->regular.source_count));
            hash = stylesheet_signature_bytes(
                hash, &family->bold.source_count,
                sizeof(family->bold.source_count));
        }
    }
    return hash;
}

uint64_t stylesheet_parse_context_signature(const Stylesheet *sheet)
{
    return stylesheet_parse_context_with_text_count(
        sheet, sheet == NULL ? 0 : sheet->generated_text_count);
}

/* What a head mark cannot cut back: root variables (rewritten in place),
   @property registrations, layers, @container queries, grid templates,
   @font-face families, keyframes, scopes and in-place rewrites. */
static uint64_t stylesheet_head_fixed_signature(const Stylesheet *sheet)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = stylesheet_signature_bytes(
        hash, &sheet->rewrite_epoch, sizeof(sheet->rewrite_epoch));
    hash = stylesheet_signature_bytes(
        hash, &sheet->variable_count, sizeof(sheet->variable_count));
    for (size_t i = 0; i < sheet->variable_count; i++) {
        /* A redeclaration stores new arena text. */
        hash = stylesheet_signature_bytes(
            hash, &sheet->variables[i].value,
            sizeof(sheet->variables[i].value));
    }
    hash = stylesheet_signature_bytes(
        hash, &sheet->registered_property_count,
        sizeof(sheet->registered_property_count));
    for (size_t i = 0; i < sheet->registered_property_count; i++) {
        /* A redefinition rewrites the entry in place with new arena text,
           which a cut would free under the kept entry. */
        hash = stylesheet_signature_bytes(
            hash, &sheet->registered_properties[i].name,
            sizeof(sheet->registered_properties[i].name));
    }
    hash = stylesheet_signature_bytes(
        hash, &sheet->layer_count, sizeof(sheet->layer_count));
    hash = stylesheet_signature_container_queries(hash, sheet);
    size_t grid[4] = {
        sheet->grid_tracks == NULL ? 0 : sheet->grid_tracks->count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->name_count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->template_count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->line_name_count
    };
    hash = stylesheet_signature_bytes(hash, grid, sizeof(grid));
    /* Not which families have slots: that follows the rules in use. */
    size_t fonts[2] = {
        sheet->web_fonts == NULL ? 0 : sheet->web_fonts->local_count,
        sheet->web_fonts == NULL ? 0 : sheet->web_fonts->stats.sources_selected
    };
    hash = stylesheet_signature_bytes(hash, fonts, sizeof(fonts));
    size_t scopes[2] = {
        sheet->scopes.adopted_source_count,
        sheet->scopes.shadow_scope_count
    };
    return stylesheet_signature_bytes(hash, scopes, sizeof(scopes));
}

static void stylesheet_head_mark_capture(Stylesheet *sheet)
{
    StyleHeadMark *mark = &sheet->head_mark;
    *mark = (StyleHeadMark) {
        .state = STYLE_HEAD_MARK_SET,
        .next_order = sheet->next_order,
        .modern_typography_mask = sheet->modern_typography_mask,
        .has_bidi_declarations = sheet->has_bidi_declarations,
        .has_multicolumn_rules = sheet->has_multicolumn_rules,
        .has_container_relative_units = sheet->has_container_relative_units,
        .image_declarations_use_variables =
            sheet->image_declarations_use_variables,
        .image_variable_overflow = sheet->image_variable_overflow,
        .image_variable_count = sheet->image_variable_count,
        .has_scroll_interaction_rules = sheet->has_scroll_interaction_rules,
        .has_cursor_rules = sheet->has_cursor_rules,
        .has_accent_rules = sheet->has_accent_rules,
        .has_anchor_rules = sheet->has_anchor_rules,
        .has_intrinsic_size_rules = sheet->has_intrinsic_size_rules,
        .anchor_name_count = sheet->anchor_name_count,
        .position_try_count = sheet->position_try_count,
        .modern_property_mask = sheet->modern_property_mask,
        .custom_rule_count = sheet->custom_rule_count,
        .transition_rule_count = sheet->transition_rule_count,
        .revert_rule_mask_count = sheet->revert_rule_mask_count,
        .declaration_count = sheet->declaration_count,
        .declaration_value_bytes = sheet->declaration_value_bytes,
        .deferred_bytes = sheet->deferred_bytes,
        .deferred_instruction_count = sheet->deferred_instruction_count,
        .math_instruction_count = sheet->math_instruction_count,
        .math_program_count = sheet->math_program_count,
        .generated_text_count = sheet->generated_text_count,
        .generated_text_bytes = sheet->generated_text_bytes,
        .image_url_count = sheet->image_url_count,
        .image_url_bytes = sheet->image_url_bytes,
        .image_url_long_bytes = sheet->image_url_long_bytes,
        .image_source_count = sheet->image_sources == NULL
            ? 0 : sheet->image_sources->count,
        .image_source_base_bytes = sheet->image_sources == NULL
            ? 0 : sheet->image_sources->retained_base_bytes,
        .border_color_set_count = sheet->border_color_set_count,
        .paint_stack_count = sheet->paint_storage == NULL
            ? 0 : sheet->paint_storage->count,
        .custom_value_long_bytes = sheet->custom_value_long_bytes,
        .text_tail = sheet->selector_chunks_tail,
        .text_tail_used = sheet->selector_chunks_tail == NULL
            ? 0 : sheet->selector_chunks_tail->used,
        .selector_bytes = sheet->selector_bytes,
        .selector_storage_bytes = sheet->selector_storage_bytes,
        .fixed = stylesheet_head_fixed_signature(sheet)
    };
}

void stylesheet_set_head_mark(Stylesheet *sheet)
{
    if (sheet != NULL) stylesheet_head_mark_capture(sheet);
}

static bool style_source_in_head(const lxb_dom_node_t *element)
{
    for (const lxb_dom_node_t *node = element->parent; node != NULL;
         node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
        if (node->local_name == LXB_TAG_HEAD) return true;
        if (node->local_name == LXB_TAG_BODY
            || node->local_name == LXB_TAG_HTML) return false;
    }
    return false;
}

static void stylesheet_head_mark_note(Stylesheet *sheet,
                                      const lxb_dom_node_t *element)
{
    StyleHeadMark *mark = &sheet->head_mark;
    if (mark->state == STYLE_HEAD_MARK_INVALID) return;
    bool head = style_source_in_head(element);
    if (mark->state == STYLE_HEAD_MARK_NONE) {
        if (!head) stylesheet_head_mark_capture(sheet);
    } else if (head) {
        mark->state = STYLE_HEAD_MARK_INVALID;
    }
}

/* Whether the mark still describes a prefix of the sheet: nothing it
   cannot undo moved, every pool only grew, and the custom, transition and
   revert records (appended in source order) split at its order. */
static bool stylesheet_head_mark_applies(const Stylesheet *sheet)
{
    const StyleHeadMark *mark = &sheet->head_mark;
    size_t image_sources = sheet->image_sources == NULL
        ? 0 : sheet->image_sources->count;
    size_t paint_stacks = sheet->paint_storage == NULL
        ? 0 : sheet->paint_storage->count;
    if (mark->fixed != stylesheet_head_fixed_signature(sheet)
        || mark->next_order > sheet->next_order
        || mark->custom_rule_count > sheet->custom_rule_count
        || mark->transition_rule_count > sheet->transition_rule_count
        || mark->revert_rule_mask_count > sheet->revert_rule_mask_count
        || mark->declaration_count > sheet->declaration_count
        || mark->declaration_value_bytes > sheet->declaration_value_bytes
        || mark->deferred_bytes > sheet->deferred_bytes
        || mark->deferred_instruction_count
               > sheet->deferred_instruction_count
        || mark->math_instruction_count > sheet->math_instruction_count
        || mark->math_program_count > sheet->math_program_count
        || mark->generated_text_count > sheet->generated_text_count
        || mark->generated_text_bytes > sheet->generated_text_bytes
        || mark->image_url_count > sheet->image_url_count
        || mark->image_url_bytes > sheet->image_url_bytes
        || mark->image_source_count > image_sources
        || mark->border_color_set_count > sheet->border_color_set_count
        || mark->paint_stack_count > paint_stacks
        || mark->custom_value_long_bytes > sheet->custom_value_long_bytes
        || mark->selector_bytes > sheet->selector_bytes) return false;
    if (mark->text_tail != NULL) {
        bool found = false;
        for (const StyleTextChunk *chunk = sheet->selector_chunks;
             chunk != NULL; chunk = chunk->next) {
            if (chunk == mark->text_tail) {
                found = chunk->used >= mark->text_tail_used;
                break;
            }
        }
        if (!found) return false;
    }
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        bool before = (sheet->custom_rules[i].order >> 8) < mark->next_order;
        if (before != (i < mark->custom_rule_count)) return false;
    }
    for (size_t i = 0; i < sheet->transition_rule_count; i++) {
        bool before =
            (sheet->transition_rules[i].order >> 8) < mark->next_order;
        if (before != (i < mark->transition_rule_count)) return false;
    }
    for (size_t i = 0; i < sheet->revert_rule_mask_count; i++) {
        bool before = sheet->revert_rule_masks[i].order < mark->next_order;
        if (before != (i < mark->revert_rule_mask_count)) return false;
    }
    return true;
}

static int stylesheet_compare_u16(const void *left, const void *right)
{
    uint16_t a = *(const uint16_t *) left, b = *(const uint16_t *) right;
    return a < b ? -1 : a > b;
}

/* Keeps the compiled selector program of the rules before `order_end`,
   packed: a rule's instructions are position-independent and run to the
   start of the next compiled rule's, so the cut leaves no unreachable
   instructions behind and the program does not grow across navigations.
   Returns the kept rules' new offsets (in rule order, to install once the
   rules are filtered), or NULL with the program dropped (it compiles again
   on first use). */
static uint16_t *stylesheet_head_pack_selector_program(
    Stylesheet *sheet, unsigned order_end, size_t kept)
{
    Budget *budget = sheet->budget;
    size_t count = sheet->count;
    size_t total = sheet->selector_program_instruction_count;
    if (!sheet->selector_program_ready || sheet->selector_program == NULL
        || sheet->selector_program_offsets == NULL || kept == 0
        || count > UINT16_MAX || total >= UINT16_MAX) {
        stylesheet_drop_selector_program(sheet);
        return NULL;
    }
    uint16_t *starts = budget_malloc(budget, count * sizeof(*starts));
    uint16_t *moved = budget_malloc(budget, count * sizeof(*moved));
    uint16_t *offsets = budget_malloc(budget, kept * sizeof(*offsets));
    StyleSelectorInstruction *program = NULL;
    bool packed = starts != NULL && moved != NULL && offsets != NULL;
    size_t distinct = 0;
    for (size_t i = 0; packed && i < count; i++) {
        uint16_t offset = sheet->selector_program_offsets[i];
        if (offset != UINT16_MAX) starts[distinct++] = offset;
    }
    if (packed && distinct > 1)
        qsort(starts, distinct, sizeof(*starts), stylesheet_compare_u16);
    size_t unique = 0;
    for (size_t i = 0; packed && i < distinct; i++) {
        if (unique == 0 || starts[unique - 1u] != starts[i])
            starts[unique++] = starts[i];
    }
    for (size_t i = 0; packed && i < unique; i++) moved[i] = UINT16_MAX;
    /* Mark the runs the kept rules use. */
    size_t live = 0;
    for (size_t i = 0; packed && i < count; i++) {
        uint16_t offset = sheet->selector_program_offsets[i];
        if (sheet->rules[i].order >= order_end || offset == UINT16_MAX)
            continue;
        const uint16_t *found = bsearch(&offset, starts, unique,
            sizeof(*starts), stylesheet_compare_u16);
        size_t k = (size_t) (found - starts);
        size_t end = k + 1u < unique ? starts[k + 1u] : total;
        if (found == NULL || end > total || end <= offset) {
            packed = false;
        } else if (moved[k] == UINT16_MAX) {
            moved[k] = 0;
            live += end - offset;
        }
    }
    if (packed && live != 0) {
        program = budget_malloc(budget, live * sizeof(*program));
        packed = program != NULL;
    }
    size_t at = 0;
    for (size_t k = 0; packed && k < unique; k++) {
        if (moved[k] == UINT16_MAX) continue;
        size_t end = k + 1u < unique ? starts[k + 1u] : total;
        size_t length = end - starts[k];
        memcpy(program + at, sheet->selector_program + starts[k],
               length * sizeof(*program));
        moved[k] = (uint16_t) at;
        at += length;
    }
    size_t compiled = 0, next = 0;
    for (size_t i = 0; packed && i < count; i++) {
        if (sheet->rules[i].order >= order_end) continue;
        uint16_t offset = sheet->selector_program_offsets[i];
        if (offset == UINT16_MAX) {
            offsets[next++] = UINT16_MAX;
            continue;
        }
        const uint16_t *found = bsearch(&offset, starts, unique,
            sizeof(*starts), stylesheet_compare_u16);
        offsets[next++] = moved[found - starts];
        compiled++;
    }
    budget_free(budget, starts);
    budget_free(budget, moved);
    if (!packed || compiled == 0) {
        budget_free(budget, offsets);
        budget_free(budget, program);
        stylesheet_drop_selector_program(sheet);
        return NULL;
    }
    budget_free(budget, sheet->selector_program);
    budget_free(budget, sheet->selector_program_offsets);
    sheet->selector_program = program;
    sheet->selector_program_offsets = NULL;
    sheet->selector_program_instruction_count = live;
    sheet->selector_program_rule_count = compiled;
    sheet->selector_program_bytes =
        kept * sizeof(*offsets) + live * sizeof(*program);
    return offsets;
}

bool stylesheet_truncate_to_head(Stylesheet *sheet, bool body_sources)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_batch_active
        || sheet->selector_append_active
        || sheet->selector_fragment_program != NULL
        || sheet->scopes.adopted_source_count != 0
        || sheet->scopes.shadow_scope_count != 0
        || sheet->head_mark.state == STYLE_HEAD_MARK_INVALID) return false;
    /* The user stylesheet is parsed after the document's sources and ends
       the head part as a body source does (stylesheet_add_user_css), so
       its rules are cut with the body and the caller adds it again. A user
       rule inside the head part would be kept and then added twice. */
    unsigned head_end = sheet->head_mark.state == STYLE_HEAD_MARK_NONE
        ? sheet->next_order : sheet->head_mark.next_order;
    for (size_t i = 0; i < sheet->count; i++)
        if (sheet->rules[i].origin != 0 && sheet->rules[i].order < head_end)
            return false;
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        if (sheet->custom_rules[i].origin != 0
            && (sheet->custom_rules[i].order >> 8) < head_end) return false;
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        if (sheet->transition_rules[i].origin != 0
            && (sheet->transition_rules[i].order >> 8) < head_end)
            return false;
    if (sheet->head_mark.state == STYLE_HEAD_MARK_NONE) return !body_sources;
    if (!stylesheet_head_mark_applies(sheet)) return false;
    const StyleHeadMark mark = sheet->head_mark;
    size_t kept = 0;
    for (size_t i = 0; i < sheet->count; i++)
        if (sheet->rules[i].order < mark.next_order) kept++;
    bool rule_index = sheet->rule_index_ready;
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
    uint16_t *program_offsets =
        stylesheet_head_pack_selector_program(sheet, mark.next_order, kept);
    kept = 0;
    size_t important = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        if (sheet->rules[i].order >= mark.next_order) continue;
        if (sheet->rules[i].important) important++;
        sheet->rules[kept++] = sheet->rules[i];
    }
    sheet->count = kept;
    sheet->important_rule_count = important;
    if (program_offsets != NULL) {
        sheet->selector_program_offsets = program_offsets;
        sheet->selector_program_ready = true;
        sheet->selector_program_attempted = true;
    }
    sheet->custom_rule_count = mark.custom_rule_count;
    sheet->transition_rule_count = mark.transition_rule_count;
    sheet->animation_rules_linked = false;
    stylesheet_note_keyframes(sheet);
    sheet->revert_rule_mask_count = mark.revert_rule_mask_count;
    for (size_t i = 0; i < mark.declaration_count; i++) {
        StyleDeclaration *d = &sheet->declarations[i];
        if ((d->deferred_program_reserved & STYLE_DEFERRED_AFTER_HEAD_MARK)
            != 0) {
            d->mask = 0;
            d->mask_high = 0;
            d->inherit_mask = 0;
            d->values_offset = 0;
            d->values_length = 0;
            d->values_flags &= STYLE_DECLARATION_VALUES_PRESCAN_MASK;
            d->deferred_program_offset = UINT32_MAX;
            d->deferred_program_count = 0;
            d->deferred_program_reserved = (uint16_t) (
                STYLE_DEFERRED_LAZY_UNPARSED | STYLE_DEFERRED_ARENA_BACKED
                | (d->deferred_program_reserved
                   & STYLE_DEFERRED_LAZY_IMPORTANT));
        }
    }
    for (size_t i = mark.declaration_count; i < sheet->declaration_count;
         i++) {
        if ((sheet->declarations[i].deferred_program_reserved
             & STYLE_DEFERRED_ARENA_BACKED) == 0) {
            budget_free(sheet->budget,
                        sheet->declarations[i].deferred_declarations);
        }
    }
    sheet->declaration_count = mark.declaration_count;
    sheet->declaration_value_bytes = mark.declaration_value_bytes;
    sheet->deferred_bytes = mark.deferred_bytes;
    for (size_t i = 0; i < sheet->declaration_index_slot_count; i++)
        sheet->declaration_index_slots[i] = UINT32_MAX;
    for (size_t i = 0; sheet->declaration_index_slots != NULL
                       && i < sheet->declaration_count; i++) {
        if (!style_declaration_index_insert(sheet, (uint32_t) i)) break;
    }
    sheet->deferred_instruction_count = mark.deferred_instruction_count;
    sheet->deferred_program_bytes = sheet->deferred_instruction_count
        * sizeof(*sheet->deferred_instructions);
    sheet->math_instruction_count = mark.math_instruction_count;
    sheet->math_program_count = mark.math_program_count;
    style_generated_texts_truncate(sheet, mark.generated_text_count);
    sheet->generated_text_bytes = mark.generated_text_bytes;
    for (size_t i = mark.image_url_count; i < sheet->image_url_count; i++) {
        budget_free(sheet->budget,
                    (unsigned char *) sheet->image_urls[i]
                        - offsetof(StyleImageReference, reference));
    }
    sheet->image_url_count = mark.image_url_count;
    sheet->image_url_bytes = mark.image_url_bytes;
    sheet->image_url_long_bytes = mark.image_url_long_bytes;
    if (sheet->image_sources != NULL) {
        for (size_t i = mark.image_source_count;
             i < sheet->image_sources->count; i++) {
            budget_free(sheet->budget,
                        sheet->image_sources->items[i].base_url);
        }
        sheet->image_sources->count = mark.image_source_count;
        sheet->image_sources->retained_base_bytes =
            mark.image_source_base_bytes;
    }
    sheet->border_color_set_count = mark.border_color_set_count;
    if (sheet->paint_storage != NULL)
        sheet->paint_storage->count = mark.paint_stack_count;
    sheet->custom_value_long_bytes = mark.custom_value_long_bytes;
    StyleTextChunk *released = mark.text_tail == NULL
        ? sheet->selector_chunks : mark.text_tail->next;
    while (released != NULL) {
        StyleTextChunk *next = released->next;
        budget_free(sheet->budget, released);
        released = next;
    }
    if (mark.text_tail == NULL) {
        sheet->selector_chunks = NULL;
    } else {
        mark.text_tail->next = NULL;
        mark.text_tail->used = mark.text_tail_used;
    }
    sheet->selector_chunks_tail = mark.text_tail;
    /* The container names a layout read were in that text; the next layout
       lists its own. */
    if (sheet->conditional_queries != NULL)
        sheet->conditional_queries->name_list_count = 0;
    sheet->selector_bytes = mark.selector_bytes;
    sheet->selector_storage_bytes = mark.selector_storage_bytes;
    sheet->modern_property_mask = mark.modern_property_mask;
    sheet->modern_typography_mask = mark.modern_typography_mask;
    sheet->has_bidi_declarations = mark.has_bidi_declarations;
    sheet->has_multicolumn_rules = mark.has_multicolumn_rules;
    sheet->has_container_relative_units = mark.has_container_relative_units;
    sheet->image_declarations_use_variables =
        mark.image_declarations_use_variables;
    sheet->image_variable_overflow = mark.image_variable_overflow;
    sheet->image_variable_count = mark.image_variable_count;
    sheet->image_variable_closure_rules = 0;
    sheet->image_variable_closure_count = 0;
    sheet->image_variable_closure_seed_count = 0;
    sheet->image_variable_closure_overflow = false;
    sheet->has_scroll_interaction_rules = mark.has_scroll_interaction_rules;
    sheet->has_cursor_rules = mark.has_cursor_rules;
    sheet->has_accent_rules = mark.has_accent_rules;
    sheet->has_anchor_rules = mark.has_anchor_rules;
    sheet->has_intrinsic_size_rules = mark.has_intrinsic_size_rules;
    sheet->anchor_name_count = mark.anchor_name_count;
    sheet->position_try_count = mark.position_try_count;
    /* The memo would skip noting a style attribute's sparse properties in
       the masks just cut back. */
    (void) stylesheet_drop_inline_scans(sheet);
    sheet->next_order = mark.next_order;
    update_cascade_ranges(sheet);
    sheet->focus_rule_index_ready = false;
    sheet->pointer_rule_index_ready = false;
    sheet->has_rule_index_ready = false;
    sheet->has_class_hashes_ready = false;
    sheet->has_attribute_memo_count = 0;
    sheet->has_attribute_memo_next = 0;
    sheet->has_plan_ready = false;
    sheet->pseudo_content_ready = false;
    sheet->user_css_changes_context = false;
    sheet->build_generation = stylesheet_next_generation();
    if (rule_index) stylesheet_prepare_rule_index(sheet);
    return true;
}

bool stylesheet_add_user_css(Stylesheet *sheet, const char *css, size_t length)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return false;
    if (length == 0) return true;
    /* What follows the document's <head> sources ends their part of the
       sheet (stylesheet_truncate_to_head). */
    if (sheet->head_mark.state == STYLE_HEAD_MARK_NONE)
        stylesheet_head_mark_capture(sheet);
    sheet->build_generation = stylesheet_next_generation();
    StyleCssTextInput input = {css, length};
    uint64_t context_before = stylesheet_parse_context_signature(sheet);
    bool parsed = stylesheet_run_parse_transaction(sheet, NULL, NULL, 1, false,
        NULL, stylesheet_parse_text_body, &input);
    if (parsed && stylesheet_parse_context_signature(sheet) != context_before)
        sheet->user_css_changes_context = true;
    return parsed;
}

bool stylesheet_rule_index_matches(const Stylesheet *sheet, size_t index,
                                   lxb_dom_node_t *node)
{
    return style_rule_selector_matches(sheet, index, node);
}

bool stylesheet_rule_indices_match_node(const Stylesheet *sheet,
                                        const size_t *indices, size_t count,
                                        lxb_dom_node_t *node)
{
    if (sheet == NULL || indices == NULL || count == 0 || node == NULL)
        return false;
    StyleMatchSubject subject = style_match_subject(sheet, node);
    for (size_t i = 0; i < count; i++) {
        size_t index = indices[i];
        if (index >= sheet->count) continue;
        if (!rule_fast_matches(sheet, &sheet->rules[index], &subject))
            continue;
        if (style_rule_selector_matches(sheet, index, node))
            return true;
    }
    return false;
}

size_t stylesheet_web_font_source_count(const Stylesheet *sheet)
{
    if (sheet == NULL || sheet->web_fonts == NULL) return 0;
    size_t count = 0;
    for (size_t i = 0; i < sheet->web_fonts->family_count; i++) {
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++)
            count += sheet->web_fonts->families[i].faces[face].source_count;
    }
    return count;
}

bool stylesheet_web_font_source(const Stylesheet *sheet, size_t index,
                                StylesheetWebFontSource *source)
{
    if (sheet == NULL || sheet->web_fonts == NULL || source == NULL) {
        return false;
    }
    for (size_t slot = 0; slot < sheet->web_fonts->family_count; slot++) {
        const StyleWebFontFamily *family =
            &sheet->web_fonts->families[slot];
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            const StyleWebFontFaceSource *selected = &family->faces[face];
            for (size_t candidate = 0;
                 candidate < selected->source_count; candidate++) {
                if (index != 0) {
                    index--;
                    continue;
                }
                *source = (StylesheetWebFontSource) {
                    .reference = selected->references[candidate],
                    .source_base_url = selected->source_bases[candidate],
                    .source_referrer_policy =
                        selected->source_bases[candidate] == NULL
                        ? NULL
                        : selected
                              ->source_referrer_policies[candidate],
                    .family_slot = (unsigned) slot,
                    .bold = sheet->web_fonts->loaded.families[slot]
                                .weights[face] >= 600,
                    .face_slot = (uint8_t) face,
                    .weight = sheet->web_fonts->loaded.families[slot]
                                  .weights[face],
                    .text_priority = selected->text_priority[candidate],
                    .tried = (selected->tried >> candidate & 1u) != 0,
                    .adjust = selected->adjust
                };
                return true;
            }
        }
    }
    return false;
}

void stylesheet_web_font_set_tried(Stylesheet *sheet, size_t index,
                                   bool tried)
{
    StylesheetWebFontSource source;
    if (!stylesheet_web_font_source(sheet, index, &source)) return;
    StyleWebFontFaceSource *face = &sheet->web_fonts
        ->families[source.family_slot].faces[source.face_slot];
    for (unsigned i = 0; i < STYLE_WEB_FONT_SOURCE_LIMIT; i++) {
        if (face->references[i] != source.reference) continue;
        face->tried = (uint8_t) (tried ? face->tried | 1u << i
                                       : face->tried & ~(1u << i));
    }
}

void stylesheet_web_fonts_restart(Stylesheet *sheet)
{
    StyleWebFonts *fonts = sheet->web_fonts;
    for (size_t i = 0; fonts != NULL && i < fonts->family_count; i++)
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++)
            if (!fonts->loaded.families[i].faces[face].loaded)
                fonts->families[i].faces[face].tried = 0;
}

size_t style_web_font_face_slot(const WebFontFamilyFaces *faces,
                                unsigned weight, unsigned weight_max)
{
    const uint16_t *weights = faces->weights;
    for (size_t i = 0; i < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; i++)
        if (weights[i] == weight && faces->weight_max[i] == weight_max)
            return i;
    size_t slot = weight >= 600 ? 1u : 0u;
    if (weights[slot] == 0) return slot;
    for (slot = 2; slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; slot++)
        if (weights[slot] == 0) break;
    return slot;
}

StyleWaitingFontFace *style_web_font_wait(Budget *budget,
                                          StyleWebFonts *fonts,
                                          const char *name, unsigned weight,
                                          unsigned weight_max, bool italic)
{
    size_t length = strlen(name) + 1u;
    StyleWaitingFontFace *face = budget_calloc(budget, 1,
                                               sizeof(*face) + length);
    if (face == NULL) return NULL;
    face->weight = (uint16_t) weight;
    face->weight_max = (uint16_t) weight_max;
    face->italic = italic;
    memcpy(face->name, name, length);
    StyleWaitingFontFace **end = &fonts->waiting;
    while (*end != NULL) end = &(*end)->next;
    *end = face;
    return face;
}

void style_web_font_release_sources(Budget *budget, StyleWebFonts *fonts,
                                    StyleWebFontFaceSource *face)
{
    for (size_t i = 0; i < face->source_count; i++) {
        size_t bytes = budget_usable_size(face->references[i])
            + (face->source_bases[i] == NULL
                   ? 0 : budget_usable_size(face->source_bases[i]));
        fonts->retained_source_bytes -= bytes <= fonts->retained_source_bytes
            ? bytes : fonts->retained_source_bytes;
        budget_free(budget, face->source_bases[i]);
        budget_free(budget, face->references[i]);
    }
    *face = (StyleWebFontFaceSource) {0};
}

/* Moves the waiting faces of the slot's family that find a place there. */
static void style_web_font_seat(Budget *budget, StyleWebFonts *fonts,
                                unsigned slot)
{
    StyleWebFontFamily *family = &fonts->families[slot];
    WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
    for (StyleWaitingFontFace **at = &fonts->waiting; *at != NULL;) {
        StyleWaitingFontFace *face = *at;
        size_t seat = face->italic != family->italic
                || strcasecmp(face->name, family->name) != 0
            ? TILEFINCH_WEB_FONT_WEIGHT_LIMIT
            : style_web_font_face_slot(faces, face->weight, face->weight_max);
        if (seat == TILEFINCH_WEB_FONT_WEIGHT_LIMIT
            || family->faces[seat].source_count != 0) {
            at = &face->next;
            continue;
        }
        family->faces[seat] = face->source;
        faces->weights[seat] = face->weight;
        faces->weight_max[seat] = face->weight_max;
        *at = face->next;
        budget_free(budget, face);
    }
}

bool stylesheet_web_font_family_slot(Stylesheet *sheet, const char *name,
                                     unsigned *slot)
{
    StyleWebFonts *fonts = sheet == NULL ? NULL : sheet->web_fonts;
    if (fonts == NULL) return false;
    /* Italic faces serve a family only when it has no others. */
    const StyleWaitingFontFace *waiting = NULL;
    unsigned at = TILEFINCH_WEB_FONT_FAMILY_LIMIT;
    for (unsigned italic = 0; italic < 2u && waiting == NULL
             && at == TILEFINCH_WEB_FONT_FAMILY_LIMIT; italic++) {
        for (unsigned i = (unsigned) fonts->family_count; i-- != 0;)
            if (fonts->families[i].italic == (italic != 0)
                && strcasecmp(fonts->families[i].name, name) == 0) at = i;
        for (waiting = fonts->waiting;
             waiting != NULL && (waiting->italic != (italic != 0)
                                 || strcasecmp(waiting->name, name) != 0);
             waiting = waiting->next) {}
        if (at != TILEFINCH_WEB_FONT_FAMILY_LIMIT) waiting = NULL;
    }
    if (waiting != NULL) {
        at = (unsigned) fonts->family_count;
        if (at < TILEFINCH_WEB_FONT_FAMILY_LIMIT) fonts->family_count++;
        else for (at = 0; at < TILEFINCH_WEB_FONT_FAMILY_LIMIT; at++) {
            unsigned used = fonts->named >> at & 1u;
            for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT;
                 face++)
                used |= fonts->loaded.families[at].faces[face].loaded
                    || fonts->families[at].faces[face].tried != 0;
            if (used == 0) break;
        }
        if (at == TILEFINCH_WEB_FONT_FAMILY_LIMIT) return false;
        StyleWebFontFamily *family = &fonts->families[at];
        WebFontFamilyFaces *faces = &fonts->loaded.families[at];
        bool italic = waiting->italic;
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            if (family->faces[face].source_count != 0) {
                StyleWaitingFontFace *kept = style_web_font_wait(
                    sheet->budget, fonts, family->name, faces->weights[face],
                    faces->weight_max[face], family->italic);
                if (kept != NULL) kept->source = family->faces[face];
                else style_web_font_release_sources(sheet->budget, fonts,
                                                    &family->faces[face]);
                family->faces[face] = (StyleWebFontFaceSource) {0};
            }
            faces->weights[face] = faces->weight_max[face] = 0;
        }
        size_t length = strlen(waiting->name) + 1u;
        memcpy(family->name, waiting->name, length);
        family->italic = italic;
        style_web_font_seat(sheet->budget, fonts, at);
    }
    if (at == TILEFINCH_WEB_FONT_FAMILY_LIMIT) return false;
    fonts->named |= (uint8_t) (1u << at);
    *slot = at;
    return true;
}

void stylesheet_web_font_want_weight(Stylesheet *sheet, unsigned slot,
                                     unsigned weight, uint8_t keep)
{
    StyleWebFonts *fonts = sheet->web_fonts;
    if (fonts == NULL || fonts->waiting == NULL
        || slot >= fonts->family_count) return;
    StyleWebFontFamily *family = &fonts->families[slot];
    WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
    size_t best = font_family_face_slot_at_weight(faces, weight, false);
    unsigned distance = best == SIZE_MAX ? UINT_MAX
        : font_weight_distance(weight, faces->weights[best],
                               faces->weight_max[best]);
    StyleWaitingFontFace **wanted_link = NULL;
    for (StyleWaitingFontFace **link = &fonts->waiting; *link != NULL;
         link = &(*link)->next) {
        StyleWaitingFontFace *at = *link;
        if (at->source.source_count == 0 || at->italic != family->italic
            || strcasecmp(at->name, family->name) != 0) continue;
        unsigned other = font_weight_distance(weight, at->weight,
                                              at->weight_max);
        if (other >= distance) continue;
        distance = other;
        wanted_link = link;
    }
    if (wanted_link == NULL) return;
    StyleWaitingFontFace *wanted = *wanted_link;
    for (size_t at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
        if ((keep >> at & 1u) != 0 || faces->faces[at].loaded
            || family->faces[at].tried != 0) continue;
        StyleWebFontFaceSource source = family->faces[at];
        uint16_t low = faces->weights[at], high = faces->weight_max[at];
        family->faces[at] = wanted->source;
        faces->weights[at] = wanted->weight;
        faces->weight_max[at] = wanted->weight_max;
        if (source.source_count == 0) {
            *wanted_link = wanted->next;
            budget_free(sheet->budget, wanted);
        } else {
            wanted->source = source;
            wanted->weight = low;
            wanted->weight_max = high;
        }
        return;
    }
}

bool stylesheet_web_font_refill(Stylesheet *sheet)
{
    StyleWebFonts *fonts = sheet->web_fonts;
    bool refilled = false;
    for (size_t slot = 0; fonts != NULL && fonts->waiting != NULL
             && slot < fonts->family_count; slot++) {
        StyleWebFontFamily *family = &fonts->families[slot];
        const WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
        for (size_t at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
            StyleWebFontFaceSource *face = &family->faces[at];
            if (face->source_count == 0 || faces->faces[at].loaded
                || face->tried != (1u << face->source_count) - 1u) continue;
            StyleWaitingFontFace **next = &fonts->waiting;
            while (*next != NULL
                   && ((*next)->italic != family->italic
                       || (*next)->weight != faces->weights[at]
                       || (*next)->weight_max != faces->weight_max[at]
                       || strcasecmp((*next)->name, family->name) != 0))
                next = &(*next)->next;
            if (*next == NULL) continue;
            StyleWaitingFontFace *taken = *next;
            style_web_font_release_sources(sheet->budget, fonts, face);
            *face = taken->source;
            *next = taken->next;
            budget_free(sheet->budget, taken);
            refilled = true;
        }
    }
    return refilled;
}

void stylesheet_use_web_font(Stylesheet *sheet, unsigned slot,
                             unsigned weight)
{
    const WebFontSet *fonts = stylesheet_web_font_set(sheet);
    if (fonts == NULL || slot >= TILEFINCH_WEB_FONT_FAMILY_LIMIT) return;
    const WebFontFamilyFaces *faces = &fonts->families[slot];
    unsigned shift = slot * TILEFINCH_WEB_FONT_WEIGHT_LIMIT;
    sheet->metric_web_font_faces |=
        (uint64_t) font_family_face_usage_mask(faces, weight) << shift;
    size_t primary = font_family_face_slot_at_weight(faces, weight, false);
    if (primary != SIZE_MAX)
        sheet->metric_web_font_primary_faces |=
            UINT64_C(1) << (shift + primary);
}

/* Whether a face has a source, and one that is not script's. */
static bool style_web_font_page_source(const StyleWebFontFaceSource *face)
{
    return face->source_count != 0
        && strncmp(face->references[0], STYLE_SCRIPT_FONT_SCHEME,
                   sizeof(STYLE_SCRIPT_FONT_SCHEME) - 1u) != 0;
}

bool stylesheet_visit_web_font_rules(const Stylesheet *sheet,
                                     StylesheetWebFontVisitor visit,
                                     void *opaque)
{
    const StyleWebFonts *fonts = sheet == NULL ? NULL : sheet->web_fonts;
    if (fonts == NULL) return true;
    for (unsigned slot = 0; slot < fonts->family_count; slot++) {
        const WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
        for (unsigned at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
            const StyleWebFontFamily *family = &fonts->families[slot];
            StylesheetWebFontRule rule = {
                family->name, faces->weights[at], faces->weight_max[at],
                slot, at, family->italic
            };
            if (style_web_font_page_source(&family->faces[at])
                && !visit(opaque, &rule)) return false;
        }
    }
    for (const StyleWaitingFontFace *face = fonts->waiting; face != NULL;
         face = face->next) {
        if (!style_web_font_page_source(&face->source)) continue;
        /* More sources of a face that has been named already. */
        bool named = false;
        for (unsigned slot = 0; slot < fonts->family_count && !named; slot++) {
            const WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
            if (fonts->families[slot].italic != face->italic
                || strcasecmp(fonts->families[slot].name, face->name) != 0)
                continue;
            for (unsigned at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++)
                named = named || (faces->weights[at] == face->weight
                                  && faces->weight_max[at] == face->weight_max
                                  && fonts->families[slot].faces[at]
                                         .source_count != 0);
        }
        for (const StyleWaitingFontFace *other = fonts->waiting;
             other != face && !named; other = other->next)
            named = other->weight == face->weight
                && other->weight_max == face->weight_max
                && other->italic == face->italic
                && strcasecmp(other->name, face->name) == 0;
        StylesheetWebFontRule rule = {
            face->name, face->weight, face->weight_max, UINT_MAX, 0,
            face->italic
        };
        if (!named && !visit(opaque, &rule)) return false;
    }
    return true;
}

FontFace *stylesheet_web_font_face(Stylesheet *sheet, unsigned family_slot,
                                   bool bold)
{
    return stylesheet_web_font_face_at(sheet, family_slot, bold ? 1u : 0u);
}

FontFace *stylesheet_web_font_face_at(Stylesheet *sheet, unsigned family_slot,
                                     unsigned face_slot)
{
    if (sheet == NULL || sheet->web_fonts == NULL
        || family_slot >= sheet->web_fonts->family_count
        || family_slot >= TILEFINCH_WEB_FONT_FAMILY_LIMIT
        || face_slot >= TILEFINCH_WEB_FONT_WEIGHT_LIMIT) return NULL;
    WebFontFamilyFaces *faces =
        &sheet->web_fonts->loaded.families[family_slot];
    return &faces->faces[face_slot];
}

const char *stylesheet_web_font_family(const Stylesheet *sheet, unsigned slot)
{
    return sheet == NULL || sheet->web_fonts == NULL
            || slot >= sheet->web_fonts->family_count
        ? NULL : sheet->web_fonts->families[slot].name;
}

WebFontSet *stylesheet_owned_web_font_set(Stylesheet *sheet)
{
    return sheet == NULL || sheet->web_fonts == NULL
           ? NULL : &sheet->web_fonts->loaded;
}

const WebFontSet *stylesheet_web_font_set(const Stylesheet *sheet)
{
    return sheet == NULL || sheet->web_fonts == NULL
           ? NULL : &sheet->web_fonts->loaded;
}

void stylesheet_share_unchanged_web_fonts(Stylesheet *target,
    const StyleWebFonts *source, size_t maximum_backend_bytes)
{
    if (target == NULL || source == NULL || target->web_fonts == source
        || target->web_fonts == NULL) return;
    /* What was in use is so again before any rule asks for it. */
    for (size_t from = 0; from < source->family_count; from++) {
        const WebFontFamilyFaces *faces = &source->loaded.families[from];
        unsigned slot = 0;
        uint8_t keep = 0;
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            if (!faces->faces[face].loaded
                || !stylesheet_web_font_family_slot(
                    target, source->families[from].name, &slot)) continue;
            stylesheet_web_font_want_weight(target, slot,
                                            faces->weights[face], keep);
            keep |= font_family_face_usage_mask(
                &target->web_fonts->loaded.families[slot],
                faces->weights[face]);
        }
    }
    for (size_t to = 0; to < target->web_fonts->family_count; to++) {
        for (size_t from = 0; from < source->family_count; from++) {
            if (strcasecmp(target->web_fonts->families[to].name,
                           source->families[from].name) != 0) continue;
            for (size_t tw = 0; tw < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; tw++) {
                StyleWebFontFaceSource *a = &target->web_fonts->families[to].faces[tw];
                if (a->source_count == 0) continue;
                for (size_t sw = 0; sw < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; sw++) {
                    const StyleWebFontFaceSource *b = &source->families[from].faces[sw];
                    const FontFace *face = &source->loaded.families[from].faces[sw];
                    if (!face->loaded || a->source_count != b->source_count
                        || target->web_fonts->loaded.families[to].weights[tw]
                            != source->loaded.families[from].weights[sw]
                        || target->web_fonts->loaded.families[to].weight_max[tw]
                            != source->loaded.families[from].weight_max[sw]) continue;
                    bool same = true;
                    for (size_t i = 0; i < a->source_count; i++) {
                        const char *ab = a->source_bases[i], *bb = b->source_bases[i];
                        if (strcmp(a->references[i], b->references[i]) != 0
                            || ((ab == NULL) != (bb == NULL))
                            || (ab && strcmp(ab, bb) != 0)
                            || strcmp(a->source_referrer_policies[i], b->source_referrer_policies[i]) != 0)
                            same = false;
                    }
                    if (same && font_face_share_encoded(
                        &target->web_fonts->loaded.families[to].faces[tw],
                        face, target->budget, face->data, face->data_length,
                        maximum_backend_bytes)) {
                        a->tried = (uint8_t) ((1u << a->source_count) - 1u);
                        target->web_fonts->loaded.families[to].faces[tw]
                            .adjust = a->adjust;
                        break;
                    }
                }
            }
            break;
        }
    }
}

void stylesheet_release_web_fonts(Budget *budget, StyleWebFonts *fonts)
{
    if (fonts == NULL) return;
    web_font_set_destroy(&fonts->loaded);
    for (size_t slot = 0; slot < fonts->family_count; slot++) {
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            StyleWebFontFaceSource *selected = &fonts->families[slot].faces[face];
            style_web_font_release_sources(budget, fonts, selected);
        }
    }
    while (fonts->waiting != NULL) {
        StyleWaitingFontFace *face = fonts->waiting;
        fonts->waiting = face->next;
        style_web_font_release_sources(budget, fonts, &face->source);
        budget_free(budget, face);
    }
    budget_free(budget, fonts);
}

bool stylesheet_web_font_stats(const Stylesheet *sheet,
                               StylesheetWebFontStats *stats)
{
    if (sheet == NULL || stats == NULL) return false;
    *stats = sheet->web_fonts == NULL
             ? (StylesheetWebFontStats) {0}
             : sheet->web_fonts->stats;
    return true;
}

void stylesheet_destroy(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    style_selector_cooperation_end(sheet);
    style_variable_cache_end(sheet);
    style_container_layout_state_clear(sheet);
    style_container_log_release(sheet);
    if (sheet->budget != NULL) {
        for (size_t i = 0; i < sheet->declaration_count; i++) {
            if ((sheet->declarations[i].deferred_program_reserved
                 & STYLE_DEFERRED_ARENA_BACKED) == 0) {
                budget_free(sheet->budget,
                            sheet->declarations[i].deferred_declarations);
            }
        }
        style_scopes_release(sheet);
        budget_free(sheet->budget, sheet->rules);
        budget_free(sheet->budget, sheet->focus_rule_indices);
        budget_free(sheet->budget, sheet->focus_custom_rule_indices);
        budget_free(sheet->budget, sheet->pointer_rule_indices);
        budget_free(sheet->budget, sheet->has_rule_indices);
        budget_free(sheet->budget, sheet->has_custom_rule_indices);
        budget_free(sheet->budget, sheet->has_class_hashes);
        style_has_plan_destroy(sheet);
        budget_free(sheet->budget, sheet->declarations);
        budget_free(sheet->budget, sheet->declaration_values);
        budget_free(sheet->budget, sheet->revert_rule_masks);
        budget_free(sheet->budget, sheet->layer_base);
        budget_free(sheet->budget, sheet->declaration_index_slots);
        StyleTextChunk *chunk = sheet->selector_chunks;
        while (chunk != NULL) {
            StyleTextChunk *next = chunk->next;
            budget_free(sheet->budget, chunk);
            chunk = next;
        }
        budget_free(sheet->budget, sheet->variables);
        style_long_values_end(sheet, NULL);
        budget_free(sheet->budget, sheet->custom_rules);
        budget_free(sheet->budget, sheet->registered_properties);
        budget_free(sheet->budget, sheet->layers);
        budget_free(sheet->budget, sheet->anchor_name_hashes);
        budget_free(sheet->budget, sheet->image_variable_hashes);
        budget_free(sheet->budget, sheet->position_try_rules);
        budget_free(sheet->budget, sheet->transition_rules);
        if (sheet->conditional_queries != NULL) {
            budget_free(sheet->budget, sheet->conditional_queries->queries);
            budget_free(sheet->budget,
                        (void *) sheet->conditional_queries->name_lists);
            budget_free(sheet->budget, sheet->conditional_queries);
        }
        if (sheet->paint_storage != NULL) {
            for (size_t block = 0;
                 block < sheet->paint_storage->capacity; block++) {
                budget_free(
                    sheet->budget, sheet->paint_storage->blocks[block]);
            }
            for (size_t i = 0; i < STYLE_PAINT_RUN_BUCKETS; i++) {
                StylePaintRun *run = sheet->paint_storage->runs[i];
                while (run != NULL) {
                    StylePaintRun *next = run->next;
                    budget_free(sheet->budget, run);
                    run = next;
                }
            }
            budget_free(sheet->budget, sheet->paint_storage->blocks);
            budget_free(sheet->budget, sheet->paint_storage->hashes);
            budget_free(sheet->budget, sheet->paint_storage);
        }
        if (sheet->grid_tracks != NULL) {
            for (size_t block = 0;
                 block < sheet->grid_tracks->capacity; block++) {
                budget_free(
                    sheet->budget, sheet->grid_tracks->blocks[block]);
            }
            budget_free(sheet->budget, sheet->grid_tracks->blocks);
            budget_free(sheet->budget, sheet->grid_tracks);
        }
        if (sheet->grid_areas != NULL) {
            StyleGridAreas *areas = sheet->grid_areas;
            for (unsigned i = 0; i < areas->name_count; i++)
                budget_free(sheet->budget, areas->names[i]);
            for (unsigned i = 0; i < areas->line_name_count; i++)
                budget_free(sheet->budget, areas->line_names[i]);
            for (unsigned i = 0; i < areas->template_count; i++)
                budget_free(sheet->budget, areas->templates[i].areas);
            budget_free(sheet->budget, sheet->grid_areas->names);
            budget_free(sheet->budget, sheet->grid_areas->line_names);
            budget_free(sheet->budget, sheet->grid_areas->templates);
            budget_free(sheet->budget, sheet->grid_areas);
        }
        budget_free(sheet->budget, sheet->border_color_sets);
        budget_free(sheet->budget, sheet->custom_rule_index);
        budget_free(sheet->budget, (void *) sheet->shadow_carriers);
        budget_free(sheet->budget, sheet->retained_gate);
        budget_free(sheet->budget, sheet->svg_raster_tokens);
        stylesheet_identity_tests_free(sheet);
        budget_free(sheet->budget, sheet->inline_scans);
        budget_free(sheet->budget, sheet->selector_attribute_names);
        budget_free(sheet->budget, sheet->deferred_instructions);
        budget_free(sheet->budget, sheet->class_tokens);
        sheet->class_tokens = NULL;
        sheet->class_tokens_refused = false;
        budget_free(sheet->budget, sheet->resolve_scratch);
        budget_free(sheet->budget, sheet->rule_index_buckets);
        budget_free(sheet->budget, sheet->rule_index_slots);
        budget_free(sheet->budget, sheet->rule_index_entries);
        budget_free(sheet->budget, sheet->rule_index_groups);
        budget_free(sheet->budget, sheet->rule_filters);
        budget_free(sheet->budget, sheet->rule_relational_tokens);
        budget_free(sheet->budget, sheet->rule_ancestor_tokens);
        budget_free(sheet->budget, sheet->selector_program);
        budget_free(sheet->budget, sheet->selector_program_offsets);
        budget_free(sheet->budget, sheet->selector_fragment_program);
        budget_free(sheet->budget, sheet->selector_fragment_offsets);
        budget_free(sheet->budget, sheet->selector_fragment_counts);
        budget_free(sheet->budget, sheet->selector_append_offsets);
        budget_free(sheet->budget, sheet->math_instructions);
        budget_free(sheet->budget, sheet->math_programs);
        style_generated_texts_truncate(sheet, 0);
        budget_free(sheet->budget, sheet->generated_texts);
        for (size_t i = 0; i < sheet->image_url_count; i++) {
            StyleImageReference *reference =
                (StyleImageReference *)
                    ((unsigned char *) sheet->image_urls[i]
                     - offsetof(StyleImageReference, reference));
            budget_free(sheet->budget, reference);
        }
        budget_free(sheet->budget, sheet->image_urls);
        if (sheet->image_sources != NULL) {
            for (size_t i = 0; i < sheet->image_sources->count; i++) {
                budget_free(sheet->budget,
                            sheet->image_sources->items[i].base_url);
            }
            budget_free(sheet->budget, sheet->image_sources->items);
            budget_free(sheet->budget, sheet->image_sources);
        }
        stylesheet_release_web_fonts(sheet->budget, sheet->web_fonts);
    }
    memset(sheet, 0, sizeof(*sheet));
}

const StyleGradient *stylesheet_background_gradient(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (stack == NULL
        || (stack->components & STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE) == 0) {
        return NULL;
    }
    for (size_t i = stack->backgrounds.count; i-- > 0;) {
        const StylePaintLayer *layer =
            style_paint_layer(&stack->backgrounds, i);
        if (layer->kind == STYLE_PAINT_IMAGE_GRADIENT) return &layer->gradient;
    }
    return NULL;
}

size_t stylesheet_box_shadow_count(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    return stack != NULL
        && (stack->components & STYLE_PAINT_COMPONENT_BOX_SHADOW) != 0
        ? stack->box_shadow_count : 0;
}

const StyleBoxShadow *stylesheet_box_shadow(
    const Stylesheet *sheet, const ComputedStyle *style, size_t index)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (stack == NULL
        || (stack->components & STYLE_PAINT_COMPONENT_BOX_SHADOW) == 0
        || index >= stack->box_shadow_count) return NULL;
    return &stack->box_shadows[index];
}

const StylePaintStack *stylesheet_paint_stack(
    const Stylesheet *sheet, uint16_t one_based_id)
{
    if (sheet == NULL || sheet->paint_storage == NULL
        || one_based_id == 0
        || one_based_id > sheet->paint_storage->count) {
        return NULL;
    }
    return style_paint_storage_const_slot(
        sheet->paint_storage, one_based_id - 1u);
}

int stylesheet_border_radius_code(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    (void) sheet;
    if (style == NULL) return 0;
    return style->border_radius;
}
