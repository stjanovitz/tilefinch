/* Inline-SVG expansion: <use> and <symbol> resolution against the page and
   external sprites, presentation inheritance, currentColor, the default
   viewport, and serialization of the expanded tree into decodable markup.
   Included once by image.c; the loading, refresh and publication of the
   resulting rasters stay there. */
typedef struct {
    Budget *budget;
    char *data;
    size_t length;
    size_t capacity;
} InlineSvgBuffer;

/* One resolved `href="#id"`. Validation resolves every reference the
   expansion will follow, so expansion reads these instead of searching a
   tree that its own copies keep changing. `instance` is the target's copy
   in the clone being expanded when the target lies inside the <svg>, else
   the page's own element. */
typedef struct {
    const lxb_char_t *id;
    size_t length;
    lxb_dom_node_t *target;
    lxb_dom_node_t *instance;
} InlineSvgReference;

typedef struct {
    const PocDocument *document;
    /* The page's <svg> being expanded: its own elements win a reference,
       then the first element of the rest of the page. */
    lxb_dom_node_t *svg;
    lxb_dom_node_t *symbols[INLINE_SVG_USE_DEPTH_LIMIT];
    /* At most one per admitted <use>. */
    InlineSvgReference references[INLINE_SVG_USE_LIMIT];
    size_t reference_count;
    size_t use_count;
    size_t expanded_nodes;
    /* Expanding: references resolve to instances and must be ones
       validation resolved. */
    bool expanding;
    size_t *id_visits;
} InlineSvgUseValidation;

static lxb_status_t inline_svg_receive(const lxb_char_t *data, size_t length,
                                       void *opaque)
{
    InlineSvgBuffer *buffer = opaque;
    if (buffer == NULL || data == NULL
        || length > INLINE_SVG_SOURCE_LIMIT - buffer->length) {
        return LXB_STATUS_ERROR;
    }
    size_t wanted = buffer->length + length + 1;
    if (wanted > buffer->capacity) {
        size_t capacity = buffer->capacity == 0 ? 512 : buffer->capacity;
        while (capacity < wanted && capacity < INLINE_SVG_SOURCE_LIMIT + 1u) {
            size_t grown = capacity <= (INLINE_SVG_SOURCE_LIMIT + 1u) / 2u
                           ? capacity * 2u : INLINE_SVG_SOURCE_LIMIT + 1u;
            if (grown <= capacity) break;
            capacity = grown;
        }
        if (capacity < wanted) return LXB_STATUS_ERROR;
        char *expanded = budget_realloc(buffer->budget, buffer->data,
                                        capacity);
        if (expanded == NULL) return LXB_STATUS_ERROR;
        buffer->data = expanded;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return LXB_STATUS_OK;
}

static lxb_dom_node_t *inline_svg_next_node(lxb_dom_node_t *root,
                                            lxb_dom_node_t *node,
                                            bool skip_children)
{
    if (!skip_children && node->first_child != NULL) {
        return node->first_child;
    }
    while (node != root && node->next == NULL) node = node->parent;
    return node == root ? NULL : node->next;
}

static bool inline_svg_definition_container(lxb_dom_node_t *node)
{
    return document_element_name_is(node, "symbol") || document_element_name_is(node, "defs");
}

static const char *inline_svg_use_href(lxb_dom_node_t *node, size_t *length)
{
    const char *href = document_attribute(node, "href", length);
    if (href == NULL) {
        href = document_attribute(node, "xlink:href", length);
    }
    return href;
}

/* External SVG sprites are a common way for responsive navigation controls
   to share a few tiny icons. Treat only the deterministic shape as an image
   resource: one rendered <use> child with a path plus bounded fragment. */
static const char *inline_svg_external_use_href(lxb_dom_node_t *root,
                                                size_t *length)
{
    if (length != NULL) *length = 0;
    if (root == NULL || !document_node_is_tag(root, LXB_TAG_SVG)) return NULL;
    lxb_dom_node_t *use = NULL;
    for (lxb_dom_node_t *child = root->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (use != NULL || !document_element_name_is(child, "use")) return NULL;
        use = child;
    }
    size_t href_length = 0;
    const char *href = use == NULL ? NULL
        : inline_svg_use_href(use, &href_length);
    if (href == NULL || href_length < 3 || href_length >= 2048) return NULL;
    size_t hash = href_length;
    while (hash != 0 && href[hash - 1] != '#') hash--;
    if (hash <= 1 || hash == href_length
        || href_length - hash > EXTERNAL_SVG_SYMBOL_ID_LIMIT) return NULL;
    for (size_t i = hash; i < href_length; i++) {
        if (href[i] == '#' || isspace((unsigned char) href[i])) return NULL;
    }
    if (length != NULL) *length = href_length;
    return href;
}

/* A linked picture filling an SVG that draws nothing else:
   <svg viewBox="0 0 24 24"><image href="logo.svg" width="100%"/></svg>. The
   element then shows it as an <img> would. */
static const char *inline_svg_linked_picture(lxb_dom_node_t *root,
                                             size_t *length)
{
    *length = 0;
    if (root == NULL || !document_node_is_tag(root, LXB_TAG_SVG)) return NULL;
    lxb_dom_node_t *picture = NULL;
    for (lxb_dom_node_t *child = root->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (picture != NULL || !document_element_name_is(child, "image"))
            return NULL;
        picture = child;
    }
    if (picture == NULL) return NULL;
    static const char *const places[] = {"width", "height", "x", "y"};
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        size_t size = 0;
        const char *value = document_attribute(picture, places[i], &size);
        if (value != NULL && !(i < 2u ? size == 4 && memcmp(value, "100%", 4) == 0
                                      : size == 1 && *value == '0'))
            return NULL;
    }
    const char *href = inline_svg_use_href(picture, length);
    if (href == NULL || *length == 0 || *length >= 2048 || *href == '#'
        || (*length > 5 && strncasecmp(href, "data:", 5) == 0)) return NULL;
    return href;
}

static bool external_svg_identifier_matches(const char *tag, size_t length,
                                             const char *wanted,
                                             size_t wanted_length)
{
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) tag[at])) at++;
        size_t name_start = at;
        while (at < length
               && (isalnum((unsigned char) tag[at]) || tag[at] == '-'
                   || tag[at] == '_' || tag[at] == ':')) at++;
        size_t name_length = at - name_start;
        while (at < length && isspace((unsigned char) tag[at])) at++;
        if (at >= length || tag[at] != '=') {
            while (at < length && !isspace((unsigned char) tag[at])) at++;
            continue;
        }
        at++;
        while (at < length && isspace((unsigned char) tag[at])) at++;
        if (at >= length || (tag[at] != '\'' && tag[at] != '"')) return false;
        char quote = tag[at++];
        size_t value_start = at;
        while (at < length && tag[at] != quote) at++;
        if (at == length) return false;
        size_t value_length = at - value_start;
        if (name_length == 2
            && strncasecmp(tag + name_start, "id", 2) == 0
            && value_length == wanted_length
            && memcmp(tag + value_start, wanted, wanted_length) == 0) {
            return true;
        }
        at++;
    }
    return false;
}

static const char external_svg_symbol_open[] = "<symbol";
#define EXTERNAL_SVG_INHERITED_LIMIT 384u
#define EXTERNAL_SVG_SYMBOL_OPEN_LENGTH (sizeof(external_svg_symbol_open) - 1u)
/* Distinct symbol tags indexed per sprite; fragments past the limit are
   found by scanning the sprite text. */
#define EXTERNAL_SVG_SYMBOL_INDEX_LIMIT 4096u

/* A complete start tag `open` ("<symbol", "<svg") at `at`: its attributes
   span [*after_name, *end) and source[*end] is the closing '>'. */
static bool external_svg_open_tag(const char *source, size_t length,
                                  size_t at, const char *open,
                                  size_t *after_name_out, size_t *end_out)
{
    size_t open_length = strlen(open);
    if (length < open_length || at > length - open_length || source[at] != '<'
        || strncasecmp(source + at, open, open_length) != 0) return false;
    size_t after_name = at + open_length;
    if (after_name >= length
        || (!isspace((unsigned char) source[after_name])
            && source[after_name] != '>')) return false;
    size_t end = after_name;
    char quote = '\0';
    while (end < length && end - at <= EXTERNAL_SVG_SYMBOL_TAG_LIMIT) {
        char c = source[end];
        if (quote != '\0') {
            if (c == quote) quote = '\0';
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '>') {
            break;
        }
        end++;
    }
    if (end == length || source[end] != '>') return false;
    *after_name_out = after_name;
    *end_out = end;
    return true;
}

static bool external_svg_symbol_tag(const char *source, size_t length,
                                    size_t at, size_t *after_name_out,
                                    size_t *end_out)
{
    return external_svg_open_tag(source, length, at, external_svg_symbol_open,
                                 after_name_out, end_out);
}

/* A file holding one icon names its root element, not a <symbol>:
   <use href="menu.svg#menu">. */
static bool external_svg_root_bounds(const char *source, size_t length,
                                     const char *identifier,
                                     size_t identifier_length,
                                     size_t *attributes_start,
                                     size_t *open_end, size_t *close_start)
{
    static const char close_name[] = "</svg";
    if (length > EXTERNAL_SVG_SYMBOL_LIMIT) return false;
    size_t after_name = 0, end = 0, at = 0;
    while (at < length && !external_svg_open_tag(source, length, at, "<svg",
                                                 &after_name, &end)) at++;
    if (at == length || !external_svg_identifier_matches(
            source + after_name, end - after_name,
            identifier, identifier_length)) return false;
    for (size_t close = length; close > end + sizeof(close_name) - 1u;) {
        close--;
        if (length - close >= sizeof(close_name) - 1u && source[close] == '<'
            && strncasecmp(source + close, close_name,
                           sizeof(close_name) - 1u) == 0) {
            *attributes_start = after_name;
            *open_end = end;
            *close_start = close;
            return true;
        }
    }
    return false;
}

static bool external_svg_symbol_close(const char *source, size_t length,
                                      size_t after_name, size_t end,
                                      size_t *attributes_start,
                                      size_t *open_end, size_t *close_start)
{
    static const char close_name[] = "</symbol";
    /* A body longer than the symbol limit is refused either way, so the
       search for its end stops there instead of at the end of the sprite. */
    size_t close = end + 1u;
    while (close + sizeof(close_name) - 1u < length
           && close - (end + 1u) <= EXTERNAL_SVG_SYMBOL_LIMIT) {
        if (source[close] == '<'
            && strncasecmp(source + close, close_name,
                           sizeof(close_name) - 1u) == 0) break;
        close++;
    }
    if (close + sizeof(close_name) - 1u >= length
        || close - (end + 1u) > EXTERNAL_SVG_SYMBOL_LIMIT) return false;
    *attributes_start = after_name;
    *open_end = end;
    *close_start = close;
    return true;
}

/* The start tags of one sprite response in document order, built once so
   each sibling icon looks its fragment up without rescanning the sprite.
   `resume` is where an unindexed tail begins when the index is full. */
typedef struct ExternalSvgSymbolIndex {
    const char *source;
    size_t length;
    uint32_t (*tags)[2];
    size_t count;
    size_t resume;
} ExternalSvgSymbolIndex;

static void external_svg_symbol_index_build(Budget *budget,
    const char *source, size_t length, ExternalSvgSymbolIndex *index)
{
    memset(index, 0, sizeof(*index));
    index->source = source;
    index->length = length;
    if (length > UINT32_MAX) return; /* Unindexed: resume scanning at 0. */
    size_t capacity = 0;
    for (size_t at = 0; at + EXTERNAL_SVG_SYMBOL_OPEN_LENGTH < length; at++) {
#ifdef TILEFINCH_TEST_FAULTS
        tilefinch_test_faults()->external_svg_symbol_scan_bytes++;
#endif
        size_t after_name = 0, end = 0;
        if (!external_svg_symbol_tag(source, length, at, &after_name, &end))
            continue;
        if (index->count == capacity) {
            size_t grown = capacity == 0 ? 32u : capacity * 2u;
            if (capacity == EXTERNAL_SVG_SYMBOL_INDEX_LIMIT) {
                index->resume = at;
                return;
            }
            uint32_t (*tags)[2] = budget_realloc(budget, index->tags,
                grown * sizeof(*tags));
            if (tags == NULL) {
                /* Unindexed: look every fragment up by scanning the text. */
                budget_free(budget, index->tags);
                index->tags = NULL;
                index->count = 0;
                index->resume = 0;
                return;
            }
            index->tags = tags;
            capacity = grown;
        }
        /* EXTERNAL_SVG_SPRITE_FETCH_LIMIT keeps every offset in 32 bits. */
        index->tags[index->count][0] = (uint32_t) after_name;
        index->tags[index->count][1] = (uint32_t) end;
        index->count++;
    }
    index->resume = length;
}

static bool external_svg_symbol_bounds(const char *source, size_t length,
                                       const ExternalSvgSymbolIndex *index,
                                       const char *identifier,
                                       size_t identifier_length,
                                       size_t *attributes_start,
                                       size_t *open_end, size_t *close_start)
{
    size_t start = 0;
    if (index != NULL && index->source == source && index->length == length) {
        for (size_t i = 0; i < index->count; i++) {
            size_t after_name = index->tags[i][0], end = index->tags[i][1];
            if (external_svg_identifier_matches(
                    source + after_name, end - after_name,
                    identifier, identifier_length))
                return external_svg_symbol_close(source, length, after_name,
                    end, attributes_start, open_end, close_start);
        }
        start = index->resume;
    }
    for (size_t at = start; at + EXTERNAL_SVG_SYMBOL_OPEN_LENGTH < length; at++) {
#ifdef TILEFINCH_TEST_FAULTS
        tilefinch_test_faults()->external_svg_symbol_scan_bytes++;
#endif
        size_t after_name = 0, end = 0;
        if (!external_svg_symbol_tag(source, length, at, &after_name, &end)
            || !external_svg_identifier_matches(
                   source + after_name, end - after_name,
                   identifier, identifier_length)) continue;
        return external_svg_symbol_close(source, length, after_name, end,
            attributes_start, open_end, close_start);
    }
    return external_svg_root_bounds(source, length, identifier,
                                    identifier_length, attributes_start,
                                    open_end, close_start);
}

static bool image_style_chain_for_node(const Stylesheet *sheet,
                                       lxb_dom_node_t *node,
                                       ComputedStyle *result)
{
    enum { MAXIMUM_ANCESTORS = 64 };
    lxb_dom_node_t *ancestors[MAXIMUM_ANCESTORS];
    size_t count = 0;
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (count == MAXIMUM_ANCESTORS) return false;
        ancestors[count++] = at;
    }
    ComputedStyle computed = {0};
    bool has_parent = false;
    while (count != 0) {
        computed = style_for_node(sheet, ancestors[--count],
                                  has_parent ? &computed : NULL);
        if (computed.display == DISPLAY_NONE || computed.hidden) return false;
        has_parent = true;
    }
    if (!has_parent) return false;
    *result = computed;
    return true;
}

static const lxb_char_t *inline_svg_node_id(lxb_dom_node_t *node,
                                            size_t *length)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return NULL;
    lxb_dom_attr_t *attr = lxb_dom_interface_element(node)->attr_id;
    return attr == NULL ? NULL : lxb_dom_attr_value(attr, length);
}

/* The first element under `root` (inclusive) whose id is `identifier`,
   leaving out the subtree at `skip`. Lexbor keeps each element's id
   attribute, so a visit is a pointer read rather than an attribute
   lookup by name. */
static lxb_dom_node_t *inline_svg_find_id(lxb_dom_node_t *root,
                                          lxb_dom_node_t *skip,
                                          const char *identifier,
                                          size_t identifier_length,
                                          size_t *visits)
{
    if (root == NULL || identifier == NULL
        || identifier_length == 0) return NULL;
    for (lxb_dom_node_t *node = root; node != NULL;
         node = inline_svg_next_node(root, node, node == skip)) {
        if (node == skip) continue;
        if (visits != NULL) (*visits)++;
        size_t id_length = 0;
        const lxb_char_t *id = inline_svg_node_id(node, &id_length);
        if (id != NULL && id_length == identifier_length
            && memcmp(id, identifier, identifier_length) == 0) {
            return node;
        }
    }
    return NULL;
}

static bool inline_svg_reference_target(lxb_dom_node_t *target)
{
    if (target == NULL || target->type != LXB_DOM_NODE_TYPE_ELEMENT
        || document_element_name_is(target, "use") || document_element_name_is(target, "defs")) {
        return false;
    }
    for (lxb_dom_node_t *at = target; at != NULL; at = at->parent) {
        if (document_node_is_tag(at, LXB_TAG_SVG)) return true;
    }
    return false;
}

static lxb_dom_node_t *inline_svg_resolve_target(
    InlineSvgUseValidation *validation, lxb_dom_node_t *use)
{
    size_t href_length = 0;
    const char *href = inline_svg_use_href(use, &href_length);
    if (href == NULL || href_length < 2 || href_length > 129
        || href[0] != '#') return NULL;
    for (size_t i = 1; i < href_length; i++) {
        if (href[i] == '#' || isspace((unsigned char) href[i])) return NULL;
    }
    const char *identifier = href + 1;
    size_t identifier_length = href_length - 1;
    const InlineSvgReference *reference = NULL;
    for (size_t i = 0; i < validation->reference_count; i++) {
        const InlineSvgReference *at = &validation->references[i];
        if (at->length == identifier_length
            && memcmp(at->id, identifier, identifier_length) == 0) {
            reference = at;
            break;
        }
    }
    if (reference == NULL && !validation->expanding
        && validation->reference_count < INLINE_SVG_USE_LIMIT) {
        lxb_dom_node_t *target = inline_svg_find_id(
            validation->svg, NULL, identifier, identifier_length,
            validation->id_visits);
        if (target == NULL && validation->document != NULL
            && validation->document->html != NULL) {
            target = inline_svg_find_id(
                lxb_dom_interface_node(validation->document->html),
                validation->svg, identifier, identifier_length,
                validation->id_visits);
        }
        size_t id_length = 0;
        const lxb_char_t *id = !inline_svg_reference_target(target) ? NULL
            : inline_svg_node_id(target, &id_length);
        if (id == NULL || id_length != identifier_length) return NULL;
        InlineSvgReference *added =
            &validation->references[validation->reference_count++];
        *added = (InlineSvgReference) {
            .id = id, .length = id_length, .target = target,
            .instance = target
        };
        reference = added;
    }
    if (reference == NULL) return NULL;
    lxb_dom_node_t *target = validation->expanding
        ? reference->instance : reference->target;
    if (target == NULL) return NULL;
    /* A <use> inside its own target would copy itself on every round. */
    for (lxb_dom_node_t *at = use->parent; at != NULL; at = at->parent) {
        if (at == target) return NULL;
    }
    return target;
}

/* The clone's copy of `target`, a node of the original <svg>. The clone is
   unexpanded and inline_svg_apply_presentation has checked that both trees
   match child for child, no deeper than INLINE_SVG_STYLE_DEPTH_LIMIT. */
static lxb_dom_node_t *inline_svg_clone_counterpart(
    lxb_dom_node_t *original_root, lxb_dom_node_t *clone_root,
    lxb_dom_node_t *target)
{
    lxb_dom_node_t *chain[INLINE_SVG_STYLE_DEPTH_LIMIT + 1u];
    size_t depth = 0;
    for (lxb_dom_node_t *at = target; at != original_root; at = at->parent) {
        if (at == NULL || depth == INLINE_SVG_STYLE_DEPTH_LIMIT + 1u) {
            return NULL;
        }
        chain[depth++] = at;
    }
    lxb_dom_node_t *copy = clone_root;
    while (depth != 0) {
        lxb_dom_node_t *wanted = chain[--depth];
        lxb_dom_node_t *original = wanted->parent->first_child;
        lxb_dom_node_t *child = copy->first_child;
        while (original != NULL && child != NULL && original != wanted) {
            original = original->next;
            child = child->next;
        }
        if (original != wanted || child == NULL) return NULL;
        copy = child;
    }
    return copy;
}

#define inline_svg_node_within document_node_within

/* Point every reference into the svg at its copy in the clone, so
   expansion draws the styled copy validation counted. */
static bool inline_svg_bind_instances(InlineSvgUseValidation *validation,
                                      lxb_dom_node_t *clone)
{
    for (size_t i = 0; i < validation->reference_count; i++) {
        InlineSvgReference *reference = &validation->references[i];
        if (!inline_svg_node_within(reference->target, validation->svg)) {
            continue;
        }
        reference->instance = inline_svg_clone_counterpart(
            validation->svg, clone, reference->target);
        if (reference->instance == NULL) return false;
    }
    validation->expanding = true;
    validation->expanded_nodes = 0;
    return true;
}

static size_t inline_svg_subtree_nodes(lxb_dom_node_t *root, size_t limit)
{
    size_t count = 0;
    for (lxb_dom_node_t *node = root->first_child; node != NULL;
         node = inline_svg_next_node(root, node, false)) {
        if (++count > limit) return count;
    }
    return count;
}

static bool inline_svg_validate_tree(InlineSvgUseValidation *validation,
                                     lxb_dom_node_t *container,
                                     size_t depth);

static bool inline_svg_validate_use(InlineSvgUseValidation *validation,
                                    lxb_dom_node_t *use, size_t depth)
{
    if (validation->use_count >= INLINE_SVG_USE_LIMIT
        || depth >= INLINE_SVG_USE_DEPTH_LIMIT) return false;
    lxb_dom_node_t *symbol = inline_svg_resolve_target(validation, use);
    if (symbol == NULL) return false;
    for (size_t i = 0; i < depth; i++) {
        if (validation->symbols[i] == symbol) return false;
    }
    size_t remaining = INLINE_SVG_EXPANSION_NODE_LIMIT
                       - validation->expanded_nodes;
    size_t nodes = inline_svg_subtree_nodes(symbol, remaining);
    if (nodes > remaining) return false;
    validation->expanded_nodes += nodes;
    validation->use_count++;
    validation->symbols[depth] = symbol;
    bool valid = inline_svg_validate_tree(validation, symbol, depth + 1);
    validation->symbols[depth] = NULL;
    return valid;
}

static bool inline_svg_validate_tree(InlineSvgUseValidation *validation,
                                     lxb_dom_node_t *container,
                                     size_t depth)
{
    for (lxb_dom_node_t *node = container->first_child; node != NULL;
         node = inline_svg_next_node(
             container, node, inline_svg_definition_container(node))) {
        if (document_element_name_is(node, "use")
            && !inline_svg_validate_use(validation, node, depth)) {
            return false;
        }
    }
    return true;
}

static bool inline_svg_skip_instance_attribute(const char *name,
                                               size_t length)
{
    static const char *const skipped[] = {
        "href", "xlink:href", "id", "x", "y", "width", "height",
        "viewBox", "preserveAspectRatio"
    };
    for (size_t i = 0; i < sizeof(skipped) / sizeof(skipped[0]); i++) {
        size_t wanted = strlen(skipped[i]);
        if (length == wanted && strncasecmp(name, skipped[i], wanted) == 0) {
            return true;
        }
    }
    return false;
}

static bool inline_svg_copy_instance_attributes(lxb_dom_element_t *target,
                                                lxb_dom_node_t *source)
{
    if (target == NULL || source == NULL
        || source->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    lxb_dom_element_t *element = lxb_dom_interface_element(source);
    for (lxb_dom_attr_t *attribute = element->first_attr;
         attribute != NULL; attribute = attribute->next) {
        size_t name_length = 0, value_length = 0;
        const lxb_char_t *name = lxb_dom_attr_qualified_name(
            attribute, &name_length);
        const lxb_char_t *value = lxb_dom_attr_value(
            attribute, &value_length);
        if (name == NULL || inline_svg_skip_instance_attribute(
                (const char *) name, name_length)) continue;
        if (lxb_dom_element_set_attribute(target, name, name_length,
                                          value, value_length) == NULL) {
            return false;
        }
    }
    return true;
}

static bool inline_svg_apply_use_translation(lxb_dom_element_t *group,
                                             lxb_dom_node_t *symbol,
                                             lxb_dom_node_t *use)
{
    size_t x_length = 0, y_length = 0, transform_length = 0;
    const char *x = document_attribute(use, "x", &x_length);
    const char *y = document_attribute(use, "y", &y_length);
    const char *transform = document_attribute(use, "transform",
                                                &transform_length);
    if (transform == NULL) {
        transform = document_attribute(symbol, "transform",
                                       &transform_length);
    }
    if ((x == NULL || x_length == 0) && (y == NULL || y_length == 0)) {
        return true;
    }
    if (x_length > 96 || y_length > 96 || transform_length > 256) {
        return false;
    }
    if (x == NULL || x_length == 0) {
        x = "0";
        x_length = 1;
    }
    if (y == NULL || y_length == 0) {
        y = "0";
        y_length = 1;
    }
    char combined[512];
    int written = snprintf(
        combined, sizeof(combined), "translate(%.*s %.*s)%s%.*s",
        (int) x_length, x, (int) y_length, y,
        transform_length == 0 ? "" : " ", (int) transform_length,
        transform == NULL ? "" : transform);
    return written > 0 && (size_t) written < sizeof(combined)
        && lxb_dom_element_set_attribute(
               group, (const lxb_char_t *) "transform", 9,
               (const lxb_char_t *) combined, (size_t) written) != NULL;
}

static bool inline_svg_expand_one_use(InlineSvgUseValidation *validation,
                                      lxb_dom_node_t *use)
{
    lxb_dom_node_t *target = inline_svg_resolve_target(validation, use);
    if (target == NULL || use->parent == NULL) return false;
    /* Validation's allowance again, now over what is really copied: an
       instance already holds its own expanded uses, each a group plus,
       for an element target, the element itself where validation counted
       only its children. */
    size_t remaining = INLINE_SVG_EXPANSION_NODE_LIMIT + INLINE_SVG_USE_LIMIT
                       - validation->expanded_nodes;
    size_t nodes = inline_svg_subtree_nodes(target, remaining);
    if (nodes > remaining) return false;
    validation->expanded_nodes += nodes;
    static const lxb_char_t group_name[] = "g";
    lxb_dom_element_t *group = lxb_dom_document_create_element(
        use->owner_document, group_name, 1, NULL);
    if (group == NULL
        || !inline_svg_copy_instance_attributes(group, target)
        || !inline_svg_copy_instance_attributes(group, use)
        || !inline_svg_apply_use_translation(group, target, use)) {
        if (group != NULL) {
            lxb_dom_node_destroy_deep(lxb_dom_interface_node(group));
        }
        return false;
    }
    lxb_dom_node_t *group_node = lxb_dom_interface_node(group);
    bool container = document_element_name_is(target, "symbol")
        || document_element_name_is(target, "g") || document_node_is_tag(target, LXB_TAG_SVG);
    lxb_dom_node_t *child = container ? target->first_child : target;
    while (child != NULL) {
        lxb_dom_node_t *next = container ? child->next : NULL;
        lxb_dom_node_t *copy = lxb_dom_node_clone(child, true);
        if (copy == NULL
            || lxb_dom_node_append_child(group_node, copy)
                   != LXB_DOM_EXCEPTION_OK) {
            if (copy != NULL && copy->parent == NULL) {
                lxb_dom_node_destroy_deep(copy);
            }
            lxb_dom_node_destroy_deep(group_node);
            return false;
        }
        child = next;
    }
    lxb_dom_node_t *parent = use->parent;
    if (lxb_dom_node_replace_child(parent, group_node, use)
            != LXB_DOM_EXCEPTION_OK) {
        lxb_dom_node_destroy_deep(group_node);
        return false;
    }
    for (size_t i = 0; i < validation->reference_count; i++) {
        lxb_dom_node_t *instance = validation->references[i].instance;
        if (instance != NULL && inline_svg_node_within(instance, use)) {
            validation->references[i].instance = NULL;
        }
    }
    lxb_dom_node_destroy_deep(use);
    return true;
}

static lxb_dom_node_t *inline_svg_first_rendered_use(lxb_dom_node_t *root)
{
    for (lxb_dom_node_t *node = root->first_child; node != NULL;
         node = inline_svg_next_node(
             root, node, inline_svg_definition_container(node))) {
        if (document_element_name_is(node, "use")) return node;
    }
    return NULL;
}

static void inline_svg_remove_symbols(lxb_dom_node_t *root)
{
    lxb_dom_node_t *node = root->first_child;
    while (node != NULL) {
        bool symbol = document_element_name_is(node, "symbol");
        lxb_dom_node_t *next = inline_svg_next_node(root, node, symbol);
        if (symbol) {
            lxb_dom_node_destroy_deep(node);
        }
        node = next;
    }
}

static bool inline_svg_apply_single_symbol_viewbox(
    InlineSvgUseValidation *validation, lxb_dom_node_t *root,
    lxb_dom_node_t *original_root)
{
    size_t existing_length = 0;
    if (document_attribute(original_root, "viewBox", &existing_length) != NULL
        || validation->use_count != 1) return true;
    lxb_dom_node_t *use = inline_svg_first_rendered_use(original_root);
    lxb_dom_node_t *symbol = use == NULL ? NULL
        : inline_svg_resolve_target(validation, use);
    size_t viewbox_length = 0;
    const char *viewbox = symbol == NULL ? NULL
        : document_attribute(symbol, "viewBox", &viewbox_length);
    if (viewbox == NULL || viewbox_length == 0) return true;
    return lxb_dom_element_set_attribute(
        lxb_dom_interface_element(root), (const lxb_char_t *) "viewBox", 7,
        (const lxb_char_t *) viewbox, viewbox_length) != NULL;
}

static bool inline_svg_apply_default_viewport(
    lxb_dom_node_t *root, const ComputedStyle *style)
{
    if (root == NULL || root->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    lxb_dom_element_t *element = lxb_dom_interface_element(root);
    size_t width_length = 0;
    size_t height_length = 0;
    const char *width_attribute = document_attribute(
        root, "width", &width_length);
    const char *height_attribute = document_attribute(
        root, "height", &height_length);
    bool width_missing = width_attribute == NULL;
    bool height_missing = height_attribute == NULL;
    char width[16] = "300";
    char height[16] = "150";
    float numeric_width = 0.0f;
    float numeric_height = 0.0f;
    if (numeric_width <= 0.0f && width_attribute != NULL
        && width_length > 0u && width_length < 32u) {
        char value[32];
        memcpy(value, width_attribute, width_length);
        value[width_length] = '\0';
        char *end = NULL;
        float parsed = strtof(value, &end);
        while (end != NULL && isspace((unsigned char) *end)) end++;
        if (end != value && (*end == '\0' || strcasecmp(end, "px") == 0)
            && isfinite(parsed) && parsed > 0.0f && parsed <= 32767.0f) {
            numeric_width = parsed;
        }
    }
    if (numeric_height <= 0.0f && height_attribute != NULL
        && height_length > 0u && height_length < 32u) {
        char value[32];
        memcpy(value, height_attribute, height_length);
        value[height_length] = '\0';
        char *end = NULL;
        float parsed = strtof(value, &end);
        while (end != NULL && isspace((unsigned char) *end)) end++;
        if (end != value && (*end == '\0' || strcasecmp(end, "px") == 0)
            && isfinite(parsed) && parsed > 0.0f && parsed <= 32767.0f) {
            numeric_height = parsed;
        }
    }
    float authored_width = numeric_width, authored_height = numeric_height;
    if (style != NULL && style->has_width && !style->width_percent
        && style->width_offset == 0 && style->width > 0
        && style->width <= 32767) {
        snprintf(width, sizeof(width), "%d", style->width);
        numeric_width = (float) style->width;
    }
    if (style != NULL && style->has_height && !style->height_percent
        && style->height > 0 && style->height <= 32767) {
        snprintf(height, sizeof(height), "%d", style->height);
        numeric_height = (float) style->height;
    }
    /* An attribute the rasterizer cannot resolve ("1em", "100%") gives way
       to its computed length. Left in place, NanoSVG read it as 0 and fell
       back to the viewBox: a 1em icon with a 0 0 256 256 viewBox became a
       256 KiB raster for a 16 px box. */
    if (!width_missing && authored_width <= 0.0f && numeric_width > 0.0f)
        width_missing = true;
    if (!height_missing && authored_height <= 0.0f && numeric_height > 0.0f)
        height_missing = true;
    /* Uniform resizing may retain the authored raster for display
       retargeting. A changed viewport ratio must instead be applied before
       viewBox mapping: stretching its old pixels distorts the artwork.
       The resolved viewport is part of the serialized cache identity. */
    if (style != NULL && style->has_width && !style->width_percent
        && style->width_offset == 0 && style->has_height && !style->height_percent
        && authored_width > 0 && authored_height > 0
        && numeric_width > 0 && numeric_height > 0
        && fabsf(numeric_width * authored_height
                 - numeric_height * authored_width) > 0.01f) {
        snprintf(width, sizeof(width), "%d", (int) ceilf(numeric_width));
        snprintf(height, sizeof(height), "%d", (int) ceilf(numeric_height));
        width_missing = height_missing = true;
    }
    /* A viewBox gives the SVG an intrinsic ratio. If exactly one dimension
       is known -- from CSS or from an attribute -- the other follows that
       ratio instead of HTML's 300x150 legacy default; a CSS height with
       width:auto must not rasterize a 300px-wide image that layout then
       stretches (BBC's logo). With neither known the raster keeps the
       300px default width and takes its height from the ratio, so layout
       scales it into its container undistorted (the NYT masthead). Only
       the 300x150 default remains for SVGs without a usable viewBox. */
    bool width_known = numeric_width > 0.0f;
    bool height_known = numeric_height > 0.0f;
    if (!width_known && !height_known && width_missing && height_missing) {
        numeric_width = 300.0f;
        width_known = true;
    }
    if (width_known != height_known
        && (width_known ? height_missing : width_missing)) {
        size_t viewbox_length = 0;
        const char *viewbox = document_attribute(
            root, "viewBox", &viewbox_length);
        if (viewbox != NULL && viewbox_length > 0u && viewbox_length < 96u) {
            char value[96];
            memcpy(value, viewbox, viewbox_length);
            value[viewbox_length] = '\0';
            for (size_t at = 0; at < viewbox_length; at++) {
                if (value[at] == ',') value[at] = ' ';
            }
            float min_x = 0.0f, min_y = 0.0f;
            float viewbox_width = 0.0f, viewbox_height = 0.0f;
            if (sscanf(value, "%f %f %f %f", &min_x, &min_y,
                       &viewbox_width, &viewbox_height) == 4
                && isfinite(viewbox_width) && isfinite(viewbox_height)
                && viewbox_width > 0.0f && viewbox_height > 0.0f) {
                if (!height_known) {
                    float derived = numeric_width * viewbox_height
                                    / viewbox_width;
                    if (isfinite(derived) && derived > 0.0f
                        && derived <= 32767.0f) {
                        numeric_height = fmaxf(1.0f, roundf(derived));
                        snprintf(height, sizeof(height), "%d",
                                 (int) numeric_height);
                    }
                } else {
                    float derived = numeric_height * viewbox_width
                                    / viewbox_height;
                    if (isfinite(derived) && derived > 0.0f
                        && derived <= 32767.0f) {
                        numeric_width = fmaxf(1.0f, roundf(derived));
                        snprintf(width, sizeof(width), "%d",
                                 (int) numeric_width);
                    }
                }
            }
        }
    }
    if (width_missing
        && lxb_dom_element_set_attribute(
               element, (const lxb_char_t *) "width", 5,
               (const lxb_char_t *) width, strlen(width)) == NULL) {
        return false;
    }
    if (height_missing
        && lxb_dom_element_set_attribute(
               element, (const lxb_char_t *) "height", 6,
               (const lxb_char_t *) height, strlen(height)) == NULL) {
        return false;
    }
    return true;
}

static bool inline_svg_value_is(const char *value, const char *wanted)
{
    return value != NULL && strcasecmp(value, wanted) == 0;
}

static const char *inline_svg_initial_presentation(const char *name)
{
    if (strcmp(name, "fill") == 0) return "#000000";
    if (strcmp(name, "stroke") == 0) return "none";
    if (strcmp(name, "fill-opacity") == 0
        || strcmp(name, "stroke-opacity") == 0
        || strcmp(name, "opacity") == 0
        || strcmp(name, "stroke-width") == 0) return "1";
    if (strcmp(name, "stroke-miterlimit") == 0) return "4";
    if (strcmp(name, "fill-rule") == 0) return "nonzero";
    if (strcmp(name, "stroke-linecap") == 0) return "butt";
    if (strcmp(name, "stroke-linejoin") == 0) return "miter";
    if (strcmp(name, "stroke-dasharray") == 0) return "none";
    if (strcmp(name, "stroke-dashoffset") == 0) return "0";
    return NULL;
}

static bool inline_svg_inherited_presentation(const char *name)
{
    return strcmp(name, "opacity") != 0;
}

typedef struct {
    const Stylesheet *sheet;
    const ComputedStyle *root_style;
    lxb_dom_node_t *nodes[INLINE_SVG_STYLE_DEPTH_LIMIT + 1u];
    uint32_t colors[INLINE_SVG_STYLE_DEPTH_LIMIT + 1u];
    size_t resolved_depth;
    /* Bit 0 for a fill, bit 1 for a stroke, that is currentColor there: the
       keyword inherits, and each element reads its own color. */
    uint8_t current[INLINE_SVG_STYLE_DEPTH_LIMIT + 1u];
} InlineSvgStyleChain;

static uint32_t inline_svg_chain_color(InlineSvgStyleChain *chain, size_t depth)
{
    if (chain == NULL || chain->root_style == NULL) return 0;
    if (depth == 0) return chain->root_style->color;
    if (depth <= chain->resolved_depth) return chain->colors[depth];
    ComputedStyle current = *chain->root_style;
    for (size_t at = 1u; at <= depth; at++) {
        if (chain->nodes[at] != NULL
            && chain->nodes[at]->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            current = style_for_node(chain->sheet, chain->nodes[at], &current);
        }
        chain->colors[at] = current.color;
    }
    chain->resolved_depth = depth;
    return current.color;
}

/* The rasterizer reads hex and rgb() colors only: settle CSS color functions
   it does not know (light-dark(), color-mix(), hsl(), ...) to the hex the
   cascade would compute, and a computed opacity to its number. MDN's logo is
   filled with light-dark(). */
static void inline_svg_settle_value(const char *name, char *value,
                                    size_t capacity)
{
    if (strchr(value, '(') != NULL && strncasecmp(value, "url(", 4) != 0
        && strncasecmp(value, "rgb", 3) != 0
        && (strcmp(name, "fill") == 0 || strcmp(name, "stroke") == 0
            || strcmp(name, "stop-color") == 0)) {
        uint32_t color = 0;
        uint8_t alpha = 255;
        if (style_color_parse(value, strlen(value), &color, &alpha)) {
            if (alpha == 0) snprintf(value, capacity, "none");
            else snprintf(value, capacity, "#%06x",
                          (unsigned) (color & UINT32_C(0xffffff)));
        }
    }
    double number = 0.0;
    if (strstr(name, "opacity") != NULL
        && style_number_function_parse(value, strlen(value), &number))
        snprintf(value, capacity, "%.3f", number);
}

static bool inline_svg_apply_presentation_value(
    const Stylesheet *sheet, lxb_dom_node_t *original,
    lxb_dom_node_t *clone, InlineSvgStyleChain *chain, size_t depth,
    const char *name, const char *css_value)
{
    /* Room for an attribute's var() references once substituted. */
    char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
    size_t name_length = strlen(name);
    bool from_css = css_value != NULL;
    bool invalid = false;
    if (from_css) snprintf(value, sizeof(value), "%s", css_value);
    if (!from_css) {
        size_t attribute_length = 0;
        const char *attribute = document_attribute(
            original, name, &attribute_length);
        if (attribute != NULL
            && attribute_length < STYLE_RETAINED_VALUE_CAPACITY) {
            memcpy(value, attribute, attribute_length);
            value[attribute_length] = '\0';
            /* Presentation attributes are CSS values: `fill="var(--x)"`
               resolves on the element exactly like the same declaration
               (the masthead logo of a large news page is filled with a
               custom property; utility-CSS tokens are oklch()). One
               that cannot resolve is invalid at computed-value time, so
               the property is unset. */
            if (strstr(value, "var(") != NULL
                && !style_resolve_value_on_node(
                       sheet, original, attribute, attribute_length,
                       value, sizeof(value))) {
                value[0] = '\0';
                invalid = true;
            }
        } else {
            value[0] = '\0';
        }
    }
    bool inherited = inline_svg_inherited_presentation(name);
    uint8_t paint = strcmp(name, "fill") == 0 ? 1u
        : strcmp(name, "stroke") == 0 ? 2u : 0u;
    chain->current[depth] &= (uint8_t) ~paint;
    if (inline_svg_value_is(value, "inherit")
        || (inherited && inline_svg_value_is(value, "unset"))) {
        value[0] = '\0';
    } else if (inline_svg_value_is(value, "initial")
               || (!inherited && inline_svg_value_is(value, "unset"))) {
        const char *initial = inline_svg_initial_presentation(name);
        if (initial == NULL) return true;
        snprintf(value, sizeof(value), "%s", initial);
    }
    if (value[0] == '\0' && inherited && clone->parent != NULL
        && clone->parent->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        size_t parent_length = 0;
        const char *parent = document_attribute(
            clone->parent, name, &parent_length);
        if (parent != NULL
            && parent_length < STYLE_RETAINED_VALUE_CAPACITY) {
            memcpy(value, parent, parent_length);
            value[parent_length] = '\0';
        }
        if (depth != 0 && (chain->current[depth - 1u] & paint) != 0)
            snprintf(value, sizeof(value), "currentcolor");
    }
    if (value[0] == '\0') {
        /* The clone still carries the unresolved var() text, which the
           rasterizer would read as an unknown colour. */
        if (invalid) {
            (void) lxb_dom_element_remove_attribute(
                lxb_dom_interface_element(clone),
                (const lxb_char_t *) name, name_length);
        }
        return true;
    }
    inline_svg_settle_value(name, value, sizeof(value));
    if (inline_svg_value_is(value, "currentcolor")) {
        chain->current[depth] |= paint;
        uint32_t color = inline_svg_chain_color(chain, depth);
        snprintf(value, sizeof(value), "#%06x",
                 (unsigned) (color & UINT32_C(0xffffff)));
    }
    return lxb_dom_element_set_attribute(
        lxb_dom_interface_element(clone),
        (const lxb_char_t *) name, name_length,
        (const lxb_char_t *) value, strlen(value)) != NULL;
}

static size_t inline_svg_plain_slot(const lxb_dom_node_t *node)
{
    uintptr_t bits = (uintptr_t) node;
    return (size_t) ((bits >> 4) ^ (bits >> 9))
        & (INLINE_SVG_PLAIN_ANCESTORS - 1u);
}

/* Fill in the inherited values the root of an inline SVG does not set itself
   from the elements around it: `button { fill: red }` colors its icon.
   Ancestors known to pass nothing on end the walk, so icons that share them
   look each one up once. */
static TILEFINCH_OUT_OF_LINE bool inline_svg_inherit_presentation(
    ImageLoadContext *context, lxb_dom_node_t *root,
    StyleRetainedPresentationValues *own)
{
    uint16_t wanted = 0;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        const char *name = style_retained_presentation_name(i);
        uint16_t bit = (uint16_t) (UINT16_C(1) << i);
        size_t length = 0;
        if (name == NULL || !inline_svg_inherited_presentation(name)) continue;
        bool set = (own->present_mask & bit) != 0;
        const char *value = set ? own->values[i]
            : document_attribute(root, name, &length);
        if (value == NULL || (set && (inline_svg_value_is(value, "inherit")
                                      || inline_svg_value_is(value, "unset"))))
            wanted |= bit;
    }
    if (wanted == 0) return true;
    if (context->svg_plain_document_generation
            != context->document->content_generation
        || context->svg_plain_stylesheet_generation
            != context->stylesheet->build_generation) {
        memset(context->svg_plain_ancestors, 0,
               sizeof(context->svg_plain_ancestors));
        context->svg_plain_document_generation =
            context->document->content_generation;
        context->svg_plain_stylesheet_generation =
            context->stylesheet->build_generation;
    }
    StyleRetainedPresentationValues outer;
    lxb_dom_node_t *first = document_flat_parent(root);
    bool plain = true;
    size_t walked = 0;
    for (lxb_dom_node_t *at = first;
         at != NULL && at->type == LXB_DOM_NODE_TYPE_ELEMENT && wanted != 0
         && walked < INLINE_SVG_OUTER_ANCESTORS;
         at = document_flat_parent(at), walked++) {
        if (context->svg_plain_ancestors[inline_svg_plain_slot(at)] == at)
            break;
        if (!style_retained_presentation_values(
                context->stylesheet, at, &outer)) return false;
        for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
            uint16_t bit = (uint16_t) (UINT16_C(1) << i);
            if ((outer.present_mask & bit) == 0
                || !inline_svg_inherited_presentation(
                       style_retained_presentation_name(i))
                || inline_svg_value_is(outer.values[i], "inherit")
                || inline_svg_value_is(outer.values[i], "unset")) continue;
            plain = false;
            if ((wanted & bit) == 0) continue;
            memcpy(own->values[i], outer.values[i], sizeof(own->values[i]));
            own->present_mask |= bit;
            wanted &= (uint16_t) ~bit;
        }
    }
    if (!plain || walked == INLINE_SVG_OUTER_ANCESTORS) return true;
    for (lxb_dom_node_t *at = first; walked != 0;
         at = document_flat_parent(at), walked--)
        context->svg_plain_ancestors[inline_svg_plain_slot(at)] = at;
    return true;
}

static bool inline_svg_apply_node_presentation(
    ImageLoadContext *context, lxb_dom_node_t *original,
    lxb_dom_node_t *clone, InlineSvgStyleChain *chain, size_t depth)
{
    StyleRetainedPresentationValues retained;
    if (!style_retained_presentation_values(
            context->stylesheet, original, &retained)
        || (depth == 0 && !inline_svg_inherit_presentation(
                              context, original, &retained))) return false;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        const char *name = style_retained_presentation_name(i);
        uint16_t bit = (uint16_t) (UINT16_C(1) << i);
        const char *css_value = (retained.present_mask & bit) != 0
            ? retained.values[i] : NULL;
        /* Layout fades the root's box by its CSS opacity. */
        if (depth == 0 && css_value != NULL && name != NULL
            && strcmp(name, "opacity") == 0) css_value = "1";
        if (name == NULL
            || !inline_svg_apply_presentation_value(
                context->stylesheet, original, clone, chain, depth, name,
                css_value)) return false;
    }
    return true;
}

static bool inline_svg_apply_presentation(
    ImageLoadContext *context, lxb_dom_node_t *original,
    lxb_dom_node_t *clone, InlineSvgStyleChain *chain,
    size_t depth, size_t *node_count)
{
    if (original == NULL || clone == NULL || chain == NULL
        || node_count == NULL || depth > INLINE_SVG_STYLE_DEPTH_LIMIT
        || ++*node_count > INLINE_SVG_STYLE_NODE_LIMIT) return false;
    chain->nodes[depth] = original;
    if (depth > 0 && chain->resolved_depth >= depth) {
        chain->resolved_depth = depth - 1u;
    }
    if (original->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        if (!inline_svg_apply_node_presentation(
                context, original, clone, chain, depth)) return false;
    }
    lxb_dom_node_t *original_child = original->first_child;
    lxb_dom_node_t *clone_child = clone->first_child;
    while (original_child != NULL && clone_child != NULL) {
        if (!inline_svg_apply_presentation(
                context, original_child, clone_child, chain,
                depth + 1, node_count)) return false;
        original_child = original_child->next;
        clone_child = clone_child->next;
    }
    return original_child == NULL && clone_child == NULL;
}

static bool inline_svg_non_rendering_element(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    size_t len = 0;
    const lxb_char_t *name = lxb_dom_element_local_name(
        lxb_dom_interface_element(node), &len);
    if (name == NULL) return false;
    return (len == 5u && strncasecmp((const char *) name, "title", 5u) == 0)
        || (len == 4u && strncasecmp((const char *) name, "desc", 4u) == 0)
        || (len == 8u && strncasecmp((const char *) name, "metadata", 8u) == 0);
}

static bool inline_svg_non_rendering_attr(const lxb_char_t *name, size_t len,
                                          bool is_root)
{
    if (is_root && len == 2u && memcmp(name, "id", 2u) == 0) return true;
    if (len == 5u && memcmp(name, "class", 5u) == 0) return true;
    if (len == 4u && memcmp(name, "role", 4u) == 0) return true;
    if (len == 8u && memcmp(name, "tabindex", 8u) == 0) return true;
    if (len == 9u && memcmp(name, "focusable", 9u) == 0) return true;
    if (len >= 5u && (memcmp(name, "data-", 5u) == 0
                      || memcmp(name, "aria-", 5u) == 0)) return true;
    return false;
}

/* The rasterizer reads a style attribute as raw text. Every presentation
   property it names is an attribute of the clone by now, resolved, and what
   places the root (transform, opacity, position) is layout's to apply: read
   again they moved an icon out of its own picture or hid it. Declarations of
   descendants the attributes do not carry stay. */
static void inline_svg_settle_style_attribute(lxb_dom_element_t *element,
                                              bool is_root)
{
    size_t length = 0;
    const char *text = document_attribute(
        lxb_dom_interface_node(element), "style", &length);
    if (text == NULL) return;
    char kept[512];
    size_t used = 0;
    for (size_t at = 0; !is_root && at < length;) {
        size_t start = at, colon = SIZE_MAX;
        unsigned depth = 0;
        for (; at < length && (text[at] != ';' || depth != 0); at++) {
            if (text[at] == '(') depth++;
            else if (text[at] == ')' && depth != 0) depth--;
            else if (text[at] == ':' && colon == SIZE_MAX) colon = at;
        }
        size_t end = at;
        if (at < length) at++;
        while (start < end && isspace((unsigned char) text[start])) start++;
        if (colon == SIZE_MAX || colon <= start) continue;
        size_t name_length = colon - start;
        while (name_length != 0
               && isspace((unsigned char) text[start + name_length - 1u]))
            name_length--;
        bool carried = memchr(text + colon, '%', end - colon) != NULL
            && name_length == 9
            && strncasecmp(text + start, "transform", 9) == 0;
        for (size_t i = 0; !carried && i < STYLE_RETAINED_PRESENTATION_COUNT;
             i++) {
            const char *name = style_retained_presentation_name(i);
            carried = name != NULL && strlen(name) == name_length
                && strncasecmp(text + start, name, name_length) == 0;
        }
        if (carried) continue;
        if (end - start + 1u > sizeof(kept) - used) break;
        memcpy(kept + used, text + start, end - start);
        used += end - start;
        kept[used++] = ';';
    }
    if (used == 0) {
        (void) lxb_dom_element_remove_attribute(
            element, (const lxb_char_t *) "style", 5);
        return;
    }
    (void) lxb_dom_element_set_attribute(
        element, (const lxb_char_t *) "style", 5,
        (const lxb_char_t *) kept, used);
}

/* Strip non-rendering DOM metadata after <use> expansion and style inlining
   so visually identical inline icons share one canonical hash and parse. */
static void inline_svg_strip_non_rendering_attrs(lxb_dom_node_t *node,
                                                 bool is_root)
{
    if (node == NULL) return;
    if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        lxb_dom_element_t *element = lxb_dom_interface_element(node);
        lxb_dom_attr_t *attr = lxb_dom_element_first_attribute(element);
        while (attr != NULL) {
            lxb_dom_attr_t *next = lxb_dom_element_next_attribute(attr);
            size_t len = 0;
            const lxb_char_t *name = lxb_dom_attr_local_name(attr, &len);
            if (name != NULL
                && inline_svg_non_rendering_attr(name, len, is_root)) {
                (void) lxb_dom_element_remove_attribute(element, name, len);
            }
            attr = next;
        }
        inline_svg_settle_style_attribute(element, is_root);
    }
    lxb_dom_node_t *child = node->first_child;
    while (child != NULL) {
        lxb_dom_node_t *next = child->next;
        if (inline_svg_non_rendering_element(child)) {
            lxb_dom_node_remove(child);
            lxb_dom_node_destroy_deep(child);
        } else {
            inline_svg_strip_non_rendering_attrs(child, false);
        }
        child = next;
    }
}

static int inline_svg_parse_px_attr(lxb_dom_node_t *root, const char *name)
{
    size_t length = 0;
    const char *attribute = document_attribute(root, name, &length);
    if (attribute == NULL || length == 0u || length >= 32u) return 0;
    char value[32];
    memcpy(value, attribute, length);
    value[length] = '\0';
    char *end = NULL;
    float parsed = strtof(value, &end);
    while (end != NULL && isspace((unsigned char) *end)) end++;
    if (end == value || (*end != '\0' && strcasecmp(end, "px") != 0)
        || !isfinite(parsed) || parsed <= 0.0f || parsed > 32767.0f) {
        return 0;
    }
    int px = (int) ceilf(parsed);
    return px > 0 && px <= 32767 ? px : 0;
}

/* The serializer writes local names, which the parser keeps in lower case;
   the rasterizer knows gradients by their exact names. */
static void inline_svg_restore_gradient_names(InlineSvgBuffer *source)
{
    static const char tail[] = "gradient";
    char *at = source->data, *end = at + source->length;
    while ((size_t) (end - at) > 16u
           && (at = memchr(at, '<', (size_t) (end - at) - 16u)) != NULL) {
        at++;
        char *name = *at == '/' ? at + 1 : at;
        if ((memcmp(name, "linear", 6) == 0 || memcmp(name, "radial", 6) == 0)
            && memcmp(name + 6, tail, sizeof(tail) - 1u) == 0) name[6] = 'G';
    }
}

static bool inline_svg_serialize_expanded(ImageLoadContext *context,
                                          lxb_dom_node_t *node,
                                          const ComputedStyle *root_style,
                                          InlineSvgBuffer *source,
                                          int *out_width, int *out_height)
{
    if (out_width != NULL) *out_width = 0;
    if (out_height != NULL) *out_height = 0;
    InlineSvgUseValidation validation = {
        .document = context->document,
        .svg = node,
        .id_visits = &context->images->stats.inline_svg_id_visits
    };
    if (!inline_svg_validate_tree(&validation, node, 0)) return false;
    lxb_dom_node_t *clone = lxb_dom_node_clone(node, true);
    size_t styled_nodes = 0;
    InlineSvgStyleChain chain = {
        .sheet = context->stylesheet,
        .root_style = root_style,
        .resolved_depth = 0
    };
    if (clone == NULL || root_style == NULL
        || !inline_svg_apply_presentation(
            context, node, clone, &chain, 0, &styled_nodes)) {
        if (clone != NULL) lxb_dom_node_destroy_deep(clone);
        return false;
    }
    if (!inline_svg_bind_instances(&validation, clone)
        || !inline_svg_apply_default_viewport(clone, root_style)
        || !inline_svg_apply_single_symbol_viewbox(
               &validation, clone, node)) {
        lxb_dom_node_destroy_deep(clone);
        return false;
    }
    size_t expanded = 0;
    lxb_dom_node_t *use = NULL;
    while ((use = inline_svg_first_rendered_use(clone)) != NULL) {
        if (expanded++ >= validation.use_count
            || !inline_svg_expand_one_use(&validation, use)) {
            lxb_dom_node_destroy_deep(clone);
            return false;
        }
    }
    inline_svg_remove_symbols(clone);
    inline_svg_strip_non_rendering_attrs(clone, true);
    if (out_width != NULL && out_height != NULL) {
        int resolved_w = inline_svg_parse_px_attr(clone, "width");
        int resolved_h = inline_svg_parse_px_attr(clone, "height");
        if (resolved_w > 0 && resolved_h > 0) {
            *out_width = resolved_w;
            *out_height = resolved_h;
        }
    }
    bool serialized = lxb_html_serialize_tree_cb(
        clone, inline_svg_receive, source) == LXB_STATUS_OK
        && source->data != NULL && source->length != 0;
    if (serialized) inline_svg_restore_gradient_names(source);
    lxb_dom_node_destroy_deep(clone);
    return serialized;
}

/* NanoSVG deliberately implements a small SVG subset and does not resolve
   the CSS currentColor keyword.  Resolve it to the root SVG's computed color
   before rasterization; this preserves the common inherited icon case while
   keeping the retained raster independent of the stylesheet lifetime. */
static void inline_svg_resolve_current_color(InlineSvgBuffer *buffer,
                                             uint32_t color)
{
    if (buffer == NULL || buffer->data == NULL) return;
    char replacement[8];
    snprintf(replacement, sizeof(replacement), "#%06x",
             (unsigned) (color & UINT32_C(0xffffff)));
    static const char keyword[] = "currentColor";
    size_t read = 0, write = 0;
    while (read < buffer->length) {
        if (buffer->length - read >= sizeof(keyword) - 1u
            && strncasecmp(buffer->data + read, keyword,
                           sizeof(keyword) - 1u) == 0) {
            memcpy(buffer->data + write, replacement, 7);
            write += 7;
            read += sizeof(keyword) - 1u;
        } else {
            buffer->data[write++] = buffer->data[read++];
        }
    }
    buffer->length = write;
    buffer->data[write] = '\0';
}

/* Append ` name="value"` for each presentation value the referencing <svg>
   and its <use> hand down to artwork kept in another file. The artwork's own
   attributes follow them and win. */
static TILEFINCH_OUT_OF_LINE size_t external_svg_inherited_attributes(
    ImageLoadContext *context, lxb_dom_node_t *root, char *output,
    size_t capacity)
{
    StyleRetainedPresentationValues levels[2];
    lxb_dom_node_t *nodes[2] = {root->first_child, root};
    while (nodes[0] != NULL && nodes[0]->type != LXB_DOM_NODE_TYPE_ELEMENT)
        nodes[0] = nodes[0]->next;
    output[0] = '\0';
    if (nodes[0] == NULL
        || !style_retained_presentation_values(
               context->stylesheet, nodes[0], &levels[0])
        || !style_retained_presentation_values(
               context->stylesheet, root, &levels[1])
        || !inline_svg_inherit_presentation(context, root, &levels[1]))
        return 0;
    size_t used = 0;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        const char *name = style_retained_presentation_name(i);
        if (name == NULL || !inline_svg_inherited_presentation(name)) continue;
        char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
        value[0] = '\0';
        for (size_t level = 0; level < 2u && value[0] == '\0'; level++) {
            size_t length = 0;
            const char *text = levels[level].values[i];
            if ((levels[level].present_mask & (UINT16_C(1) << i)) == 0) {
                text = document_attribute(nodes[level], name, &length);
                if (text == NULL || length >= STYLE_RETAINED_VALUE_CAPACITY)
                    continue;
            } else length = strlen(text);
            if (!style_resolve_value_on_node(context->stylesheet, nodes[level],
                                             text, length, value, sizeof(value))
                || inline_svg_value_is(value, "inherit")
                || inline_svg_value_is(value, "unset")) value[0] = '\0';
        }
        if (inline_svg_value_is(value, "initial"))
            snprintf(value, sizeof(value), "%s",
                     inline_svg_initial_presentation(name));
        inline_svg_settle_value(name, value, sizeof(value));
        /* A paint server named here is in the page, not in that file. */
        if (value[0] == '\0' || strpbrk(value, "\"<>&") != NULL
            || strncasecmp(value, "url(", 4) == 0) continue;
        int added = snprintf(output + used, capacity - used, " %s=\"%s\"",
                             name, value);
        if (added < 0 || (size_t) added >= capacity - used) {
            output[used] = '\0';
            break;
        }
        used += (size_t) added;
    }
    return used;
}

static bool external_svg_materialize_symbol(
    ImageLoadContext *context, lxb_dom_node_t *node,
    const FetchResult *fetched, InlineSvgBuffer *output)
{
    size_t href_length = 0;
    const char *href = inline_svg_external_use_href(node, &href_length);
    if (href == NULL || fetched == NULL || fetched->data == NULL
        || output == NULL) return false;
    size_t fragment = href_length;
    while (fragment != 0 && href[fragment - 1] != '#') fragment--;
    if (fragment == 0 || fragment == href_length) return false;
    size_t attributes_start = 0, open_end = 0, close_start = 0;
    if (!external_svg_symbol_bounds(
            fetched->data, fetched->length, context->external_svg_symbols,
            href + fragment,
            href_length - fragment, &attributes_start, &open_end,
            &close_start)) return false;

    ComputedStyle style = {0};
    if (!image_style_chain_for_node(context->stylesheet, node, &style)) {
        return false;
    }
    int width = style.has_width && !style.width_percent
                && style.width_offset == 0 && style.width > 0
                && style.width <= 1024 ? style.width : 16;
    int height = style.has_height && !style.height_percent
                 && style.height > 0 && style.height <= 1024
                 ? style.height : width;
    size_t attributes_length = open_end - attributes_start;
    size_t content_start = open_end + 1u;
    size_t content_length = close_start - content_start;
    if (attributes_length > EXTERNAL_SVG_SYMBOL_TAG_LIMIT
        || content_length > EXTERNAL_SVG_SYMBOL_LIMIT) return false;
    char inherited[EXTERNAL_SVG_INHERITED_LIMIT];
    size_t inherited_length = external_svg_inherited_attributes(
        context, node, inherited, sizeof(inherited));
    size_t capacity = attributes_length + content_length + inherited_length
        + 192u;
    output->budget = context->budget;
    output->data = budget_malloc(context->budget, capacity);
    if (output->data == NULL) return false;
    output->capacity = capacity;
    /* With a viewBox the artwork scales to the box, whatever size the
       sprite gives itself; the rasterizer takes the last of two sizes. */
    char size[48] = "";
    for (size_t i = attributes_start; i + 8u < open_end; i++) {
        if (strncasecmp(fetched->data + i, "viewBox=", 8) != 0) continue;
        snprintf(size, sizeof(size), " width=\"%d\" height=\"%d\"",
                 width, height);
        break;
    }
    int prefix = snprintf(
        output->data, capacity,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" "
        "height=\"%d\"%s%.*s%s>",
        width, height, inherited, (int) attributes_length,
        fetched->data + attributes_start, size);
    if (prefix < 0 || (size_t) prefix >= capacity
        || content_length > capacity - (size_t) prefix - 7u) {
        budget_free(context->budget, output->data);
        memset(output, 0, sizeof(*output));
        return false;
    }
    memcpy(output->data + prefix, fetched->data + content_start,
           content_length);
    output->length = (size_t) prefix + content_length;
    memcpy(output->data + output->length, "</svg>", 7u);
    output->length += 6u;
    inline_svg_resolve_current_color(output, style.color);
    return true;
}
