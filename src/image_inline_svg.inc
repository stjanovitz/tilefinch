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

/* One `href="#id"` or `url(#id)`. Every reference the expansion will follow
   is looked up before it, so expansion reads these instead of searching a
   tree that its own copies keep changing. `target` is NULL for a name no
   element has. `instance` is what a <use> copies: the target's copy in the
   clone being expanded when the target lies inside the <svg>, else a styled
   copy of the page's element, which the table owns. */
typedef struct {
    const char *id;
    size_t length;
    lxb_dom_node_t *target;
    lxb_dom_node_t *instance;
    bool owned;
} InlineSvgReference;

typedef struct {
    Budget *budget;
    const PocDocument *document;
    /* The page's <svg> being expanded: its own elements win a reference,
       then the first element of the rest of the page. */
    lxb_dom_node_t *svg;
    InlineSvgReference *references;
    size_t reference_count, reference_capacity;
    size_t use_count;
    size_t expanded_nodes;
    /* The copies have reached their limit: later ones are left out. */
    bool full;
    /* Text is drawn, so the fonts around it matter. */
    bool has_text;
    /* A name no element of the page has. */
    bool lacks_definition;
    /* A <use> was left out. */
    bool left_out;
    /* Memory ran out. */
    bool failed;
    size_t *id_visits;
} InlineSvgReferences;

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
        while (capacity < wanted) capacity *= 2u;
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
            uint32_t (*tags)[2] = budget_realloc_array(
                budget, index->tags, grown, sizeof(*tags));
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

/* Finds the elements named by the references from `first` on that have none
   yet: the first one with the id under `root` (inclusive), leaving out the
   subtree at `skip`. One walk answers all of them. */
static void inline_svg_find_references(InlineSvgReferences *table,
                                       size_t first, lxb_dom_node_t *root,
                                       lxb_dom_node_t *skip)
{
    size_t wanted = 0;
    for (size_t i = first; i < table->reference_count; i++)
        wanted += table->references[i].target == NULL;
    for (lxb_dom_node_t *node = root; node != NULL && wanted != 0;
         node = inline_svg_next_node(root, node, node == skip)) {
        if (node == skip) continue;
        if (table->id_visits != NULL) (*table->id_visits)++;
        size_t length = 0;
        const lxb_char_t *id = inline_svg_node_id(node, &length);
        if (id == NULL || length == 0) continue;
        for (size_t i = first; i < table->reference_count; i++) {
            InlineSvgReference *at = &table->references[i];
            if (at->target != NULL || at->length != length
                || memcmp(at->id, id, length) != 0) continue;
            at->target = node;
            wanted--;
            break;
        }
    }
}

static lxb_dom_node_t *inline_svg_page_root(const InlineSvgReferences *table)
{
    return table->document == NULL || table->document->html == NULL ? NULL
        : lxb_dom_interface_node(table->document->html);
}

/* The table's entry for an id, added when new; SIZE_MAX without memory. */
static size_t inline_svg_reference(InlineSvgReferences *table,
                                   const char *id, size_t length, bool add)
{
    for (size_t i = 0; i < table->reference_count; i++)
        if (table->references[i].length == length
            && memcmp(table->references[i].id, id, length) == 0) return i;
    if (!add) return SIZE_MAX;
    if (table->reference_count == table->reference_capacity) {
        size_t capacity = table->reference_capacity == 0 ? 8u
            : table->reference_capacity * 2u;
        InlineSvgReference *grown = budget_realloc_array(
            table->budget, table->references, capacity, sizeof(*grown));
        if (grown == NULL) {
            table->failed = true;
            return SIZE_MAX;
        }
        table->references = grown;
        table->reference_capacity = capacity;
    }
    table->references[table->reference_count] =
        (InlineSvgReference) {.id = id, .length = length};
    return table->reference_count++;
}

static size_t inline_svg_use_reference(InlineSvgReferences *table,
                                       lxb_dom_node_t *use, bool add)
{
    size_t length = 0;
    const char *href = inline_svg_use_href(use, &length);
    while (length != 0 && isspace((unsigned char) *href)) { href++; length--; }
    while (length != 0 && isspace((unsigned char) href[length - 1u])) length--;
    return length < 2u || href[0] != '#' ? SIZE_MAX
        : inline_svg_reference(table, href + 1, length - 1u, add);
}

static bool inline_svg_reference_target(lxb_dom_node_t *target)
{
    if (target == NULL || target->type != LXB_DOM_NODE_TYPE_ELEMENT
        || document_element_name_is(target, "defs")) {
        return false;
    }
    for (lxb_dom_node_t *at = target; at != NULL; at = at->parent) {
        if (document_node_is_tag(at, LXB_TAG_SVG)) return true;
    }
    return false;
}

/* Notes what the drawn content of `root` refers to. */
static void inline_svg_collect_uses(InlineSvgReferences *table,
                                    lxb_dom_node_t *root)
{
    for (lxb_dom_node_t *node = root; node != NULL;
         node = inline_svg_next_node(
             root, node, node != root && inline_svg_definition_container(node))) {
        if (document_element_name_is(node, "text")) table->has_text = true;
        if (!document_element_name_is(node, "use")) continue;
        table->use_count++;
        (void) inline_svg_use_reference(table, node, true);
    }
}

/* Every reference a <use> of the <svg> follows, directly or through what it
   draws. */
static bool inline_svg_collect_references(InlineSvgReferences *table)
{
    inline_svg_collect_uses(table, table->svg);
    for (size_t read = 0; read < table->reference_count;) {
        size_t first = read, last = table->reference_count;
        inline_svg_find_references(table, first, table->svg, NULL);
        inline_svg_find_references(table, first, inline_svg_page_root(table),
                                   table->svg);
        for (; read < last; read++) {
            lxb_dom_node_t *target = table->references[read].target;
            if (!inline_svg_reference_target(target)) target = NULL;
            table->lacks_definition |= target == NULL;
            table->references[read].target = target;
            if (target != NULL) inline_svg_collect_uses(table, target);
        }
    }
    return !table->failed;
}

/* The clone's copy of `target`, a node of the original <svg>, found from
   its place among its siblings: both trees still match child for child. */
static lxb_dom_node_t *inline_svg_clone_counterpart(
    lxb_dom_node_t *original_root, lxb_dom_node_t *clone_root,
    lxb_dom_node_t *target)
{
    lxb_dom_node_t *original = original_root, *copy = clone_root;
    while (original != target) {
        original = original->first_child;
        copy = copy->first_child;
        while (original != NULL && copy != NULL
               && !document_node_within(target, original)) {
            original = original->next;
            copy = copy->next;
        }
        if (original == NULL || copy == NULL) return NULL;
    }
    return copy;
}

#define inline_svg_node_within document_node_within

static size_t inline_svg_subtree_nodes(lxb_dom_node_t *root, size_t limit)
{
    size_t count = 0;
    for (lxb_dom_node_t *node = root; node != NULL && count <= limit;
         node = inline_svg_next_node(root, node, false)) count++;
    return count;
}

/* Counts a copy of `target` against the limit on copied nodes. */
static bool inline_svg_admit_copy(InlineSvgReferences *table,
                                  lxb_dom_node_t *target)
{
    size_t left = table->expanded_nodes >= INLINE_SVG_EXPANSION_NODE_LIMIT ? 0
        : INLINE_SVG_EXPANSION_NODE_LIMIT - table->expanded_nodes;
    size_t nodes = table->full ? left + 1u
        : inline_svg_subtree_nodes(target, left);
    table->full = nodes > left;
    if (!table->full) table->expanded_nodes += nodes;
    return !table->full;
}

static void inline_svg_references_free(InlineSvgReferences *table)
{
    for (size_t i = 0; i < table->reference_count; i++)
        if (table->references[i].owned)
            lxb_dom_node_destroy_deep(table->references[i].instance);
    budget_free(table->budget, table->references);
    table->references = NULL;
    table->reference_count = table->reference_capacity = 0;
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

/* Adds a new `name` element to *content, which then names it. */
static lxb_dom_element_t *inline_svg_append(lxb_dom_node_t **content,
                                            const char *name)
{
    static const char svg_namespace[] = "http://www.w3.org/2000/svg";
    lxb_dom_element_t *element = lxb_dom_element_create(
        (*content)->owner_document, (const lxb_char_t *) name, strlen(name),
        (const lxb_char_t *) svg_namespace, sizeof(svg_namespace) - 1u,
        NULL, 0, NULL, 0, true);
    if (element == NULL) return NULL;
    lxb_dom_node_t *node = lxb_dom_interface_node(element);
    if (lxb_dom_node_append_child(*content, node) != LXB_DOM_EXCEPTION_OK) {
        lxb_dom_node_destroy_deep(node);
        return NULL;
    }
    *content = node;
    return element;
}

/* The place of a <use>, inside what its own transform does. */
static bool inline_svg_apply_use_translation(lxb_dom_node_t **content,
                                             lxb_dom_node_t *use)
{
    size_t x_length = 0, y_length = 0;
    const char *x = document_attribute(use, "x", &x_length);
    const char *y = document_attribute(use, "y", &y_length);
    if (x_length > 96 || y_length > 96) return true;
    if (x_length == 0) x = "0";
    if (y_length == 0) y = "0";
    if (strncmp(x, "0", x_length + 1u) == 0
        && strncmp(y, "0", y_length + 1u) == 0) return true;
    char moved[224];
    int written = snprintf(
        moved, sizeof(moved), "translate(%.*s %.*s)",
        x_length == 0 ? 1 : (int) x_length, x,
        y_length == 0 ? 1 : (int) y_length, y);
    lxb_dom_element_t *group = inline_svg_append(content, "g");
    return group != NULL
        && lxb_dom_element_set_attribute(
               group, (const lxb_char_t *) "transform", 9,
               (const lxb_char_t *) moved, (size_t) written) != NULL;
}

/* Whether a viewport of this viewBox, written the same way, already gives
   the size of a <use>; a missing size fills the viewport. */
static bool inline_svg_viewbox_fits(const char *viewbox, size_t length,
                                    const char *const size[2],
                                    const size_t size_length[2])
{
    size_t at = 0;
    for (unsigned part = 0; part < 4u; part++) {
        while (at < length && (viewbox[at] == ','
                               || isspace((unsigned char) viewbox[at]))) at++;
        size_t start = at;
        while (at < length && viewbox[at] != ','
               && !isspace((unsigned char) viewbox[at])) at++;
        if (part >= 2u && size[part - 2u] != NULL
            && (at - start != size_length[part - 2u]
                || memcmp(viewbox + start, size[part - 2u], at - start) != 0))
            return false;
    }
    return true;
}

/* A <symbol> or <svg> with a viewBox scales its artwork to the size of the
   <use>: the artwork then goes into a nested <svg>, put into *content, unless
   the viewport around the <use> is the same one. */
static TILEFINCH_OUT_OF_LINE bool inline_svg_add_use_viewport(
    lxb_dom_node_t *target, lxb_dom_node_t *use, lxb_dom_node_t **content)
{
    static const char *const names[] = {
        "width", "height", "viewBox", "preserveAspectRatio", "overflow"
    };
    enum { NAMES = sizeof(names) / sizeof(names[0]) };
    const char *values[NAMES];
    size_t lengths[NAMES];
    for (size_t i = 0; i < NAMES; i++) {
        values[i] = i < 2u ? document_attribute(use, names[i], &lengths[i])
                           : NULL;
        if (values[i] == NULL
            && (i >= 2u || document_node_is_tag(target, LXB_TAG_SVG)
                || document_element_name_is(target, "symbol")))
            values[i] = document_attribute(target, names[i], &lengths[i]);
        /* "auto" and a negative size fill the viewport. */
        if (i < 2u && values[i] != NULL
            && (lengths[i] == 0
                || (lengths[i] == 4u && memcmp(values[i], "100%", 4) == 0)
                || (values[i][0] != '.'
                    && !isdigit((unsigned char) values[i][0]))))
            values[i] = NULL;
    }
    if (values[2] == NULL) return true;
    lxb_dom_node_t *outer = use->parent;
    while (outer != NULL && !document_node_is_tag(outer, LXB_TAG_SVG))
        outer = outer->parent;
    size_t outer_length = 0;
    const char *outer_viewbox = outer == NULL ? NULL
        : document_attribute(outer, "viewBox", &outer_length);
    if (outer_viewbox != NULL && outer_length == lengths[2]
        && memcmp(outer_viewbox, values[2], outer_length) == 0
        && inline_svg_viewbox_fits(values[2], outer_length, values, lengths))
        return true;
    lxb_dom_element_t *viewport = inline_svg_append(content, "svg");
    bool okay = viewport != NULL;
    for (size_t i = 0; okay && i < NAMES; i++)
        okay = values[i] == NULL
            || lxb_dom_element_set_attribute(
                   viewport, (const lxb_char_t *) names[i], strlen(names[i]),
                   (const lxb_char_t *) values[i], lengths[i]) != NULL;
    return okay;
}

/* On the group that stands for a <use>: the reference it drew. A <use>
   inside a group of its own reference goes round in a circle. */
static const char inline_svg_use_mark[] = "data-tilefinch-use";

static bool inline_svg_use_circles(lxb_dom_node_t *use, size_t reference,
                                   const lxb_dom_node_t *target)
{
    for (lxb_dom_node_t *at = use->parent;
         at != NULL && at->type == LXB_DOM_NODE_TYPE_ELEMENT;
         at = at->parent) {
        if (at == target) return true;
        const char *mark = document_attribute(at, inline_svg_use_mark, NULL);
        if (mark != NULL && strtoul(mark, NULL, 10) == reference) return true;
    }
    return false;
}

/* Fills `group` with what `use` draws. False without memory. */
static bool inline_svg_fill_use(InlineSvgReferences *table,
                                lxb_dom_node_t *use, size_t reference,
                                lxb_dom_node_t *target, lxb_dom_node_t *group)
{
    char mark[24];
    int length = snprintf(mark, sizeof(mark), "%zu", reference);
    lxb_dom_node_t *content = group;
    if (!inline_svg_copy_instance_attributes(
            lxb_dom_interface_element(group), use)
        || lxb_dom_element_set_attribute(
               lxb_dom_interface_element(group),
               (const lxb_char_t *) inline_svg_use_mark,
               sizeof(inline_svg_use_mark) - 1u,
               (const lxb_char_t *) mark, (size_t) length) == NULL
        || !inline_svg_apply_use_translation(&content, use)) return false;
    bool viewport = document_element_name_is(target, "symbol")
        || document_node_is_tag(target, LXB_TAG_SVG);
    if (viewport) {
        /* Its paint is under that of the <use>, not the same. */
        lxb_dom_element_t *inner = inline_svg_append(&content, "g");
        if (inner == NULL
            || !inline_svg_copy_instance_attributes(inner, target)
            || !inline_svg_add_use_viewport(target, use, &content))
            return false;
        table->expanded_nodes += 2u;
    }
    for (lxb_dom_node_t *child = viewport ? target->first_child : target;
         child != NULL; child = viewport ? child->next : NULL) {
        lxb_dom_node_t *copy = lxb_dom_node_clone(child, true);
        if (copy == NULL) return false;
        if (lxb_dom_node_append_child(content, copy)
                != LXB_DOM_EXCEPTION_OK) {
            lxb_dom_node_destroy_deep(copy);
            return false;
        }
    }
    return true;
}

/* Replaces `use` with a group of what it draws, or with nothing when that
   is missing, a circle or past the limit. Returns the element to go on
   with. */
static lxb_dom_node_t *inline_svg_expand_one_use(InlineSvgReferences *table,
                                                 lxb_dom_node_t *root,
                                                 lxb_dom_node_t *use)
{
    size_t reference = inline_svg_use_reference(table, use, false);
    lxb_dom_node_t *target = reference == SIZE_MAX ? NULL
        : table->references[reference].instance;
    lxb_dom_node_t *group = NULL;
    if (target != NULL && !inline_svg_use_circles(use, reference, target)
        && inline_svg_admit_copy(table, target)) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            use->owner_document, (const lxb_char_t *) "g", 1, NULL);
        group = element == NULL ? NULL : lxb_dom_interface_node(element);
        if (group == NULL
            || !inline_svg_fill_use(table, use, reference, target, group)) {
            if (group != NULL) lxb_dom_node_destroy_deep(group);
            table->failed = true;
            return NULL;
        }
        lxb_dom_node_insert_before(use, group);
    }
    lxb_dom_node_t *next = group != NULL ? group
        : inline_svg_next_node(root, use, true);
    table->left_out |= group == NULL;
    for (size_t i = 0; i < table->reference_count; i++) {
        lxb_dom_node_t **instance = &table->references[i].instance;
        if (*instance != NULL && !table->references[i].owned
            && inline_svg_node_within(*instance, use))
            *instance = *instance == use ? group : NULL;
    }
    lxb_dom_node_remove(use);
    lxb_dom_node_destroy_deep(use);
    return next;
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
    InlineSvgReferences *table, lxb_dom_node_t *root,
    lxb_dom_node_t *original_root)
{
    size_t existing_length = 0;
    if (document_attribute(original_root, "viewBox", &existing_length) != NULL
        || table->use_count != 1) return true;
    lxb_dom_node_t *use = inline_svg_first_rendered_use(original_root);
    size_t reference = use == NULL ? SIZE_MAX
        : inline_svg_use_reference(table, use, false);
    lxb_dom_node_t *symbol = reference == SIZE_MAX ? NULL
        : table->references[reference].target;
    /* A <use> with a place of its own is a smaller viewport, and so is a
       symbol with a size. */
    static const char *const places[] = {"x", "y", "width", "height"};
    for (size_t i = 0; symbol != NULL && i < 6u; i++) {
        size_t length = 0;
        const char *value = document_attribute(
            i < 4u ? use : symbol, places[i < 4u ? i : i - 2u], &length);
        if (value != NULL && length != 0
            && !(length == 1u && *value == '0' && i < 2u)
            && !(length == 4u && memcmp(value, "100%", 4) == 0)) return true;
    }
    size_t viewbox_length = 0;
    const char *viewbox = symbol == NULL ? NULL
        : document_attribute(symbol, "viewBox", &viewbox_length);
    if (viewbox == NULL || viewbox_length == 0) return true;
    return lxb_dom_element_set_attribute(
        lxb_dom_interface_element(root), (const lxb_char_t *) "viewBox", 7,
        (const lxb_char_t *) viewbox, viewbox_length) != NULL;
}

/* The part of a declared width or height that holds the drawing: border-box
   sizes count the element's padding and border. */
static int inline_svg_content_size(const ComputedStyle *style, int size,
                                   bool across)
{
    if (!style->box_sizing_border_box) return size;
    const int edges[] = {
        across ? style->padding.left : style->padding.top,
        across ? style->padding.right : style->padding.bottom,
        across ? style->border.left : style->border.top,
        across ? style->border.right : style->border.bottom
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        /* A percentage or calc() length has no size before layout. */
        if (edges[i] > 0 && edges[i] <= 32767) size -= edges[i];
    }
    return size > 0 ? size : 1;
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
    size_t box_length = 0;
    bool has_box = document_attribute(root, "viewBox", &box_length) != NULL;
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
        int across = inline_svg_content_size(style, style->width, true);
        snprintf(width, sizeof(width), "%d", across);
        numeric_width = (float) across;
    }
    if (style != NULL && style->has_height && !style->height_percent
        && style->height > 0 && style->height <= 32767) {
        int down = inline_svg_content_size(style, style->height, false);
        snprintf(height, sizeof(height), "%d", down);
        numeric_height = (float) down;
    }
    /* An attribute the rasterizer cannot resolve ("1em", "100%") gives way
       to its computed length, or to the ratio below when only the other
       side has one. Left in place, NanoSVG reads it as 0 and falls back to
       the viewBox, whatever size that is. */
    if (authored_width <= 0.0f
        && (!has_box || numeric_width > 0.0f || numeric_height > 0.0f))
        width_missing = true;
    if (authored_height <= 0.0f
        && (!has_box || numeric_width > 0.0f || numeric_height > 0.0f))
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
    if (strcmp(name, "text-anchor") == 0) return "start";
    if (strcmp(name, "dominant-baseline") == 0) return "auto";
    if (strcmp(name, "paint-order") == 0) return "normal";
    if (strcmp(name, "stop-color") == 0) return "#000000";
    if (strcmp(name, "stop-opacity") == 0) return "1";
    if (strcmp(name, "vector-effect") == 0) return "none";
    return NULL;
}

static bool inline_svg_is_shape(const lxb_dom_node_t *node)
{
    static const char *const names[] = {"path", "rect", "circle", "ellipse",
                                        "line", "polyline", "polygon"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (document_element_name_is((lxb_dom_node_t *) node, names[i]))
            return true;
    return false;
}

/* The styles from the <svg> down to the element being read. Too large for
   the stack: the caller allocates it. */
typedef struct {
    ImageLoadContext *context;
    struct {
        lxb_dom_node_t *node;
        ComputedStyle *style;
        /* Bit 0 for a fill, bit 1 for a stroke, that is currentColor there:
           the keyword inherits, and each element reads its own color. */
        uint8_t current;
    } *levels;
    size_t capacity;
    /* The styles of levels up to this one belong to their nodes. */
    size_t resolved_depth;
    bool has_text;
    StyleRetainedPresentationValues own, outer;
} InlineSvgStyleChain;

static uint32_t inline_svg_style_rgba(const ComputedStyle *style)
{
    return (style->color << 8) | style->color_alpha;
}

static InlineSvgStyleChain *inline_svg_style_chain_new(
    ImageLoadContext *context, lxb_dom_node_t *root,
    const ComputedStyle *root_style, bool has_text)
{
    Budget *budget = context->budget;
    InlineSvgStyleChain *chain = budget_calloc(budget, 1, sizeof(*chain));
    if (chain == NULL) return NULL;
    chain->context = context;
    chain->has_text = has_text;
    chain->levels = budget_calloc(budget, 8, sizeof(*chain->levels));
    chain->capacity = chain->levels == NULL ? 0 : 8u;
    ComputedStyle *style = budget_malloc(budget, sizeof(*style));
    if (chain->levels == NULL || style == NULL) {
        budget_free(budget, style);
        budget_free(budget, chain->levels);
        budget_free(budget, chain);
        return NULL;
    }
    *style = *root_style;
    chain->levels[0].node = root;
    chain->levels[0].style = style;
    return chain;
}

static void inline_svg_style_chain_free(InlineSvgStyleChain *chain)
{
    if (chain == NULL) return;
    Budget *budget = chain->context->budget;
    for (size_t i = 0; i < chain->capacity; i++)
        budget_free(budget, chain->levels[i].style);
    budget_free(budget, chain->levels);
    budget_free(budget, chain);
}

/* Makes `node` the element at `depth`, below those already there. */
static bool inline_svg_chain_enter(InlineSvgStyleChain *chain, size_t depth,
                                   lxb_dom_node_t *node)
{
    if (depth == chain->capacity) {
        size_t capacity = chain->capacity * 2u;
        void *grown = budget_realloc_array(
            chain->context->budget, chain->levels, capacity,
            sizeof(*chain->levels));
        if (grown == NULL) return false;
        chain->levels = grown;
        memset(chain->levels + chain->capacity, 0,
               (capacity - chain->capacity) * sizeof(*chain->levels));
        chain->capacity = capacity;
    }
    if (depth != 0 && chain->resolved_depth >= depth)
        chain->resolved_depth = depth - 1u;
    chain->levels[depth].node = node;
    chain->levels[depth].current = 0;
    return true;
}

/* The computed style of the element at `depth`, or NULL without memory. */
static const ComputedStyle *inline_svg_chain_style(InlineSvgStyleChain *chain,
                                                   size_t depth)
{
    while (chain->resolved_depth < depth) {
        size_t at = chain->resolved_depth + 1u;
        if (chain->levels[at].style == NULL) {
            chain->levels[at].style = budget_malloc(
                chain->context->budget, sizeof(ComputedStyle));
            if (chain->levels[at].style == NULL) return NULL;
        }
        *chain->levels[at].style = style_for_node(
            chain->context->stylesheet, chain->levels[at].node,
            chain->levels[at - 1u].style);
        chain->resolved_depth = at;
    }
    return chain->levels[depth].style;
}

/* An 0xRRGGBBAA colour as #rrggbb, or #rrggbbaa when it is translucent. */
static void inline_svg_color_text(char *text, size_t capacity, uint32_t rgba)
{
    bool opaque = (rgba & 255u) == 255u;
    snprintf(text, capacity, opaque ? "#%06x" : "#%08x",
             (unsigned) (opaque ? rgba >> 8 : rgba));
}

/* Settle CSS color functions (light-dark(), color-mix(), hsl(), ...) to the
   hex the cascade would compute, so the markup names what is drawn, and a
   computed opacity to its number. */
static void inline_svg_settle_value(const char *name, char *value,
                                    size_t capacity)
{
    if (strchr(value, '(') != NULL && strncasecmp(value, "url(", 4) != 0
        && (strcmp(name, "fill") == 0 || strcmp(name, "stroke") == 0
            || strcmp(name, "stop-color") == 0)) {
        uint32_t color = 0;
        uint8_t alpha = 255;
        if (style_color_parse(value, strlen(value), &color, &alpha))
            inline_svg_color_text(value, capacity,
                                  (color << 8) | alpha);
    }
    double number = 0.0;
    if (strstr(name, "opacity") != NULL
        && style_number_function_parse(value, strlen(value), &number))
        snprintf(value, capacity, "%.3f", number);
}

static bool inline_svg_set_attribute(lxb_dom_node_t *node, const char *name,
                                     const char *value)
{
    return lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node), (const lxb_char_t *) name,
        strlen(name), (const lxb_char_t *) value, strlen(value)) != NULL;
}

static bool inline_svg_apply_presentation_value(
    InlineSvgStyleChain *chain, size_t depth, lxb_dom_node_t *clone,
    const char *name, bool inherited, const char *css_value)
{
    /* Room for an attribute's var() references once substituted. */
    char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
    lxb_dom_node_t *original = chain->levels[depth].node;
    size_t attribute_length = 0;
    const char *attribute = document_attribute(original, name,
                                               &attribute_length);
    uint8_t paint = strcmp(name, "fill") == 0 ? 1u
        : strcmp(name, "stroke") == 0 ? 2u : 0u;
    if (css_value == NULL && attribute == NULL
        && (depth == 0 || (chain->levels[depth - 1u].current & paint) == 0))
        return true;
    if (attribute != NULL && attribute_length >= STYLE_RETAINED_VALUE_CAPACITY)
        attribute_length = 0;
    snprintf(value, sizeof(value), "%.*s",
             css_value != NULL ? (int) strlen(css_value)
                               : (int) attribute_length,
             css_value != NULL ? css_value : attribute == NULL ? "" : attribute);
    /* Presentation attributes are CSS values: `fill="var(--x)"` resolves on
       the element exactly like the same declaration. One that cannot
       resolve is invalid at computed-value time, so the property is unset. */
    if (css_value == NULL && strstr(value, "var(") != NULL
        && !style_resolve_value_on_node(
               chain->context->stylesheet, original, attribute,
               attribute_length, value, sizeof(value))) value[0] = '\0';
    bool unset = inline_svg_value_is(value, "unset");
    if (inline_svg_value_is(value, "inherit") || (inherited && unset)) {
        value[0] = '\0';
    } else if (inline_svg_value_is(value, "initial") || unset) {
        const char *initial = inline_svg_initial_presentation(name);
        snprintf(value, sizeof(value), "%s", initial == NULL ? "" : initial);
    }
    if (value[0] == '\0') {
        /* The rasterizer inherits by itself, except the element's own color
           for a paint that is currentColor further up. */
        if (depth != 0 && (chain->levels[depth - 1u].current & paint) != 0) {
            chain->levels[depth].current |= paint;
            const ComputedStyle *style = inline_svg_chain_style(chain, depth);
            if (style == NULL) return false;
            uint32_t rgba = inline_svg_style_rgba(style);
            if (rgba != inline_svg_style_rgba(chain->levels[depth - 1u].style)) {
                inline_svg_color_text(value, sizeof(value), rgba);
                return inline_svg_set_attribute(clone, name, value);
            }
        }
        /* The clone's own attribute gives way to what is inherited. */
        if (attribute != NULL && attribute_length != 0)
            (void) lxb_dom_element_remove_attribute(
                lxb_dom_interface_element(clone),
                (const lxb_char_t *) name, strlen(name));
        return true;
    }
    inline_svg_settle_value(name, value, sizeof(value));
    if (inline_svg_value_is(value, "currentcolor")) {
        chain->levels[depth].current |= paint;
        const ComputedStyle *style = inline_svg_chain_style(chain, depth);
        if (style == NULL) return false;
        inline_svg_color_text(value, sizeof(value),
                              inline_svg_style_rgba(style));
    }
    return inline_svg_set_attribute(clone, name, value);
}

/* What a rule gives an element in properties that ComputedStyle holds. One
   that differs from the parent's in an inherited property was declared, and
   overrides the attribute; the rasterizer inherits the others. */
static TILEFINCH_OUT_OF_LINE bool inline_svg_apply_computed(
    InlineSvgStyleChain *chain, size_t depth, lxb_dom_node_t *clone)
{
    static const char *const drawn[] = {
        "g", "svg", "use", "a", "switch", "text", "tspan", "textPath",
        "image"
    };
    lxb_dom_node_t *original = chain->levels[depth].node;
    bool shape = !image_name_is_any(original, drawn,
                                    sizeof(drawn) / sizeof(drawn[0]));
    if (shape && !inline_svg_is_shape(original)) return true;
    const ComputedStyle *style = inline_svg_chain_style(chain, depth);
    if (style == NULL) return false;
    const ComputedStyle *parent = depth == 0 ? NULL
        : chain->levels[depth - 1u].style;
    const Stylesheet *sheet = chain->context->stylesheet;
    bool okay = true;
    char value[STYLE_RETAINED_VALUE_CAPACITY];
    if (parent != NULL) {
        if (style->display == DISPLAY_NONE)
            return inline_svg_set_attribute(clone, "display", "none");
        if (style->visibility_hidden != parent->visibility_hidden)
            okay = inline_svg_set_attribute(
                clone, "visibility",
                style->visibility_hidden ? "hidden" : "visible");
        /* A declaration on the element is still there to be read. */
        const char *own = document_attribute(original, "style", NULL);
        const char *moves = own == NULL ? NULL : strstr(own, "transform");
        const float *turn = style_transform_turn(sheet, style);
        if ((style->has_transform || turn != NULL)
            && (moves == NULL || strchr(moves, 'v') != NULL)) {
            style_transform_matrix_text(sheet, style, 0, 0, value,
                                        sizeof(value));
            okay &= inline_svg_set_attribute(clone, "transform", value);
        }
        if (style_retained_property_value(sheet, original, "clip-path", 9,
                                          value, sizeof(value))
            && strncasecmp(value, "url(", 4) == 0)
            okay &= inline_svg_set_attribute(clone, "clip-path", value);
    }
    if (shape || !chain->has_text) return okay;
    int size = style->font_size * 64 + style->font_size_fraction;
    if (parent != NULL ? size != parent->font_size * 64
                                     + parent->font_size_fraction
                       : size != 16 * 64
                         && document_attribute(original, "font-size", NULL)
                                == NULL) {
        snprintf(value, sizeof(value), "%g", size / 64.0);
        okay &= inline_svg_set_attribute(clone, "font-size", value);
    }
    if (parent != NULL ? style->font_weight != parent->font_weight
                       : style->font_bold) {
        snprintf(value, sizeof(value), "%u", (unsigned) style->font_weight);
        okay &= inline_svg_set_attribute(clone, "font-weight", value);
    }
    if (style->font_italic != (parent != NULL && parent->font_italic))
        okay &= inline_svg_set_attribute(
            clone, "font-style", style->font_italic ? "italic" : "normal");
    FontFamily family = style->font_family;
    if (parent != NULL ? family != parent->font_family
                       : family != FONT_SANS
                         && document_attribute(original, "font-family", NULL)
                                == NULL) {
        /* The page's own faces are not at hand there. */
        if (family >= TILEFINCH_WEB_FONT_BASE)
            family = (FontFamily) ((family - TILEFINCH_WEB_FONT_BASE)
                                   % TILEFINCH_WEB_FONT_FAMILY_STRIDE);
        snprintf(value, sizeof(value), SVG_FONT_FAMILY_MARK "%u",
                 (unsigned) family);
        okay &= inline_svg_set_attribute(clone, "font-family", value);
    }
    return okay;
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
   look each one up once. `outer` is room for one ancestor's values. */
static TILEFINCH_OUT_OF_LINE bool inline_svg_inherit_presentation(
    ImageLoadContext *context, lxb_dom_node_t *root,
    StyleRetainedPresentationValues *own,
    StyleRetainedPresentationValues *outer)
{
    uint32_t wanted = 0;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_INHERITED; i++) {
        uint32_t bit = UINT32_C(1) << i;
        size_t length = 0;
        bool set = (own->present_mask & bit) != 0;
        const char *value = set ? own->values[i]
            : document_attribute(root, style_retained_presentation_name(i),
                                 &length);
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
                context->stylesheet, at, outer)) return false;
        for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_INHERITED; i++) {
            uint32_t bit = UINT32_C(1) << i;
            if ((outer->present_mask & bit) == 0
                || inline_svg_value_is(outer->values[i], "inherit")
                || inline_svg_value_is(outer->values[i], "unset")) continue;
            plain = false;
            if ((wanted & bit) == 0) continue;
            memcpy(own->values[i], outer->values[i], sizeof(own->values[i]));
            own->present_mask |= bit;
            wanted &= ~bit;
        }
    }
    if (!plain || walked == INLINE_SVG_OUTER_ANCESTORS) return true;
    for (lxb_dom_node_t *at = first; walked != 0;
         at = document_flat_parent(at), walked--)
        context->svg_plain_ancestors[inline_svg_plain_slot(at)] = at;
    return true;
}

static bool inline_svg_apply_node_presentation(InlineSvgStyleChain *chain,
                                               size_t depth,
                                               lxb_dom_node_t *clone)
{
    ImageLoadContext *context = chain->context;
    lxb_dom_node_t *original = chain->levels[depth].node;
    StyleRetainedPresentationValues *own = &chain->own;
    if (!style_retained_presentation_values(context->stylesheet, original, own)
        || (depth == 0 && !inline_svg_inherit_presentation(
                              context, original, own, &chain->outer)))
        return false;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_COUNT; i++) {
        const char *name = style_retained_presentation_name(i);
        const char *css_value = (own->present_mask & (UINT32_C(1) << i)) != 0
            ? own->values[i] : NULL;
        bool inherited = i < STYLE_RETAINED_PRESENTATION_INHERITED;
        if (depth == 0 && !inherited) {
            /* Layout fades and turns the root's box. */
            if (strcmp(name, "opacity") != 0) continue;
            if (css_value != NULL) css_value = "1";
        }
        if (!inline_svg_apply_presentation_value(chain, depth, clone, name,
                                                 inherited, css_value))
            return false;
    }
    return inline_svg_apply_computed(chain, depth, clone);
}

/* Writes the styles of `original` and what it holds, the element at `depth`
   of the chain, into its copy `clone` as attributes. */
static bool inline_svg_apply_presentation(InlineSvgStyleChain *chain,
                                          lxb_dom_node_t *original,
                                          lxb_dom_node_t *clone, size_t depth)
{
    lxb_dom_node_t *at = original, *copy = clone;
    for (size_t styled = 0; styled < INLINE_SVG_STYLE_NODE_LIMIT;) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            styled++;
            if (!inline_svg_chain_enter(chain, depth, at)
                || !inline_svg_apply_node_presentation(chain, depth, copy))
                return false;
        }
        if (at->first_child != NULL && copy->first_child != NULL) {
            at = at->first_child;
            copy = copy->first_child;
            depth++;
            continue;
        }
        while (at != original && (at->next == NULL || copy->next == NULL)) {
            at = at->parent;
            copy = copy->parent;
            depth--;
        }
        if (at == original) break;
        at = at->next;
        copy = copy->next;
    }
    return true;
}

/* A copy of an element of the page outside the <svg>, with its styles. What
   its rules leave open comes from where it is put. */
static lxb_dom_node_t *inline_svg_styled_copy(InlineSvgStyleChain *chain,
                                              lxb_dom_node_t *target)
{
    lxb_dom_node_t *copy = lxb_dom_node_clone(target, true);
    if (copy != NULL
        && !inline_svg_apply_presentation(chain, target, copy, 1u)) {
        lxb_dom_node_destroy_deep(copy);
        copy = NULL;
    }
    return copy;
}

/* Gives every reference what its <use> copies. */
static bool inline_svg_bind_instances(InlineSvgReferences *table,
                                      InlineSvgStyleChain *chain,
                                      lxb_dom_node_t *clone)
{
    for (size_t i = 0; i < table->reference_count; i++) {
        InlineSvgReference *reference = &table->references[i];
        if (reference->target == NULL) continue;
        if (inline_svg_node_within(reference->target, table->svg)) {
            reference->instance = inline_svg_clone_counterpart(
                table->svg, clone, reference->target);
            continue;
        }
        size_t limit = INLINE_SVG_EXPANSION_NODE_LIMIT;
        if (inline_svg_subtree_nodes(reference->target, limit) > limit)
            continue;
        reference->instance = inline_svg_styled_copy(chain, reference->target);
        reference->owned = reference->instance != NULL;
        if (!reference->owned) return false;
    }
    return true;
}

static bool inline_svg_non_rendering_element(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    size_t len = 0;
    const lxb_char_t *name = lxb_dom_element_local_name(
        lxb_dom_interface_element(node), &len);
    if (name == NULL) return false;
    return (len == 5u && (strncasecmp((const char *) name, "title", 5u) == 0
                          /* Applied by now, with the page's other rules. */
                          || strncasecmp((const char *) name, "style", 5u)
                                 == 0))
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
        bool carried = name_length == 9
            && strncasecmp(text + start, "transform", 9) == 0
            && (memchr(text + colon, '%', end - colon) != NULL
                || memchr(text + colon, 'v', end - colon) != NULL);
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

/* A started animation's kept value, "name=value" in an engine marker, is
   what the clone draws for the attribute it names. */
static void inline_svg_apply_animated_value(lxb_dom_element_t *element,
                                            lxb_dom_attr_t *marker)
{
    size_t length = 0;
    const lxb_char_t *text = lxb_dom_attr_value(marker, &length);
    const lxb_char_t *split = text == NULL ? NULL : memchr(text, '=', length);
    if (split == NULL || split == text) return;
    (void) lxb_dom_element_set_attribute(
        element, text, (size_t) (split - text), split + 1,
        length - (size_t) (split - text) - 1u);
}

/* Strip non-rendering DOM metadata after <use> expansion and style inlining
   so visually identical inline icons share one canonical hash and parse. */
static void inline_svg_strip_non_rendering_attrs(lxb_dom_node_t *root)
{
    for (lxb_dom_node_t *node = root, *next; node != NULL; node = next) {
        bool dropped = node != root && inline_svg_non_rendering_element(node);
        next = inline_svg_next_node(root, node, dropped);
        if (dropped) {
            lxb_dom_node_remove(node);
            lxb_dom_node_destroy_deep(node);
            continue;
        }
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        lxb_dom_element_t *element = lxb_dom_interface_element(node);
        lxb_dom_attr_t *attr = lxb_dom_element_first_attribute(element);
        while (attr != NULL) {
            lxb_dom_attr_t *after = lxb_dom_element_next_attribute(attr);
            size_t len = 0;
            const lxb_char_t *name = lxb_dom_attr_local_name(attr, &len);
            static const char animated[] = "data-tilefinch-animated-";
            if (name != NULL && len > sizeof(animated) - 1u
                && memcmp(name, animated, sizeof(animated) - 1u) == 0)
                inline_svg_apply_animated_value(element, attr);
            if (name != NULL
                && inline_svg_non_rendering_attr(name, len, node == root)) {
                (void) lxb_dom_element_remove_attribute(element, name, len);
            }
            attr = after;
        }
        inline_svg_settle_style_attribute(element, node == root);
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
   the rasterizer knows elements by their exact names. */
static void inline_svg_restore_names(InlineSvgBuffer *source)
{
    static const char names[][15] = {
        "linearGradient", "radialGradient", "clipPath", "textPath",
        "foreignObject"
    };
    char *at = source->data, *end = at + source->length;
    while ((at = memchr(at, '<', (size_t) (end - at))) != NULL) {
        char *name = ++at;
        if (name != end && *name == '/') name++;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            size_t length = strlen(names[i]);
            if ((size_t) (end - name) > length
                && strncasecmp(name, names[i], length) == 0)
                memcpy(name, names[i], length);
        }
    }
}

/* Notes the definitions that attributes of `root` and what it holds name. */
static void inline_svg_collect_definitions(InlineSvgReferences *table,
                                           lxb_dom_node_t *root)
{
    static const char *const linked[] = {
        "linearGradient", "radialGradient", "pattern"
    };
    for (lxb_dom_node_t *node = root; node != NULL;
         node = inline_svg_next_node(root, node, false)) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        bool gradient = image_name_is_any(node, linked, 3);
        for (lxb_dom_attr_t *attribute =
                 lxb_dom_interface_element(node)->first_attr;
             attribute != NULL; attribute = attribute->next) {
            size_t name_length = 0, length = 0;
            const lxb_char_t *name = lxb_dom_attr_qualified_name(
                attribute, &name_length);
            const char *value = (const char *) lxb_dom_attr_value(
                attribute, &length);
            /* Outlines are long and name nothing. */
            if (name == NULL || value == NULL || *name == 'd' || *name == 'p')
                continue;
            size_t at = 0;
            if (!gradient || name_length < 4u
                || memcmp(name + name_length - 4u, "href", 4) != 0) {
                while (at + 5u < length && memcmp(value + at, "url(", 4) != 0)
                    at++;
                if (at + 5u >= length) continue;
                at += 4u;
                if (value[at] == '\'' || value[at] == '"') at++;
            }
            if (at >= length || value[at] != '#') continue;
            size_t start = ++at;
            while (at < length && strchr("'\") \t", value[at]) == NULL) at++;
            if (at != start)
                (void) inline_svg_reference(table, value + start, at - start,
                                            true);
        }
    }
}

/* Gradients, clips, masks and filters may be defined in another <svg> of the
   page. Each one the artwork names and does not hold is copied to its end,
   and what a copy names in turn is looked up in the next round. */
static TILEFINCH_OUT_OF_LINE bool inline_svg_copy_definitions(
    InlineSvgReferences *table, InlineSvgStyleChain *chain,
    lxb_dom_node_t *clone)
{
    static const char *const kinds[] = {
        "linearGradient", "radialGradient", "clipPath", "mask", "filter",
        "pattern", "marker"
    };
    inline_svg_references_free(table);
    inline_svg_collect_definitions(table, clone);
    for (size_t read = 0; read < table->reference_count && !table->failed;) {
        size_t first = read, last = table->reference_count;
        inline_svg_find_references(table, first, clone, NULL);
        for (size_t i = first; i < last; i++)
            table->references[i].instance = table->references[i].target;
        inline_svg_find_references(table, first, inline_svg_page_root(table),
                                   table->svg);
        for (; read < last && !table->failed; read++) {
            lxb_dom_node_t *target = table->references[read].target;
            table->lacks_definition |= target == NULL;
            if (target == NULL || table->references[read].instance != NULL
                || !image_name_is_any(target, kinds,
                                      sizeof(kinds) / sizeof(kinds[0]))
                || !inline_svg_admit_copy(table, target)) continue;
            lxb_dom_node_t *copy = inline_svg_styled_copy(chain, target);
            if (copy == NULL) return false;
            if (lxb_dom_node_append_child(clone, copy)
                    != LXB_DOM_EXCEPTION_OK) {
                lxb_dom_node_destroy_deep(copy);
                return false;
            }
            inline_svg_collect_definitions(table, copy);
        }
    }
    return !table->failed;
}

/* pointer-events:all and its like: a press inside a shape without a fill
   counts. The nearest attribute or inline declaration answers. */
static bool inline_svg_takes_inside(lxb_dom_node_t *node)
{
    for (; node != NULL && node->ns == LXB_NS_SVG; node = node->parent) {
        const char *value = document_attribute(node, "style", NULL);
        value = value == NULL ? NULL : strstr(value, "pointer-events:");
        value = value != NULL ? value + 15
            : document_attribute(node, "pointer-events", NULL);
        if (value == NULL) continue;
        while (*value == ' ') value++;
        return *value == 'a' || *value == 'f' || *value == 'b';
    }
    return false;
}

#define INLINE_SVG_NUMBER "tf"
/* Numbers the shapes of CLONE after the elements of NODE they came from,
   for images_svg_node_at. */
static void inline_svg_number_shapes(lxb_dom_node_t *node,
                                     lxb_dom_node_t *clone)
{
    lxb_dom_node_t *at = node, *copy = clone;
    for (unsigned number = 0; at != NULL && copy != NULL;
         at = inline_svg_next_node(node, at, false),
         copy = inline_svg_next_node(clone, copy, false)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        number++;
        if (!inline_svg_is_shape(at) && !document_element_name_is(at, "use"))
            continue;
        char text[16];
        int length = snprintf(text, sizeof(text), "%u",
                              number * 2u + inline_svg_takes_inside(at));
        (void) lxb_dom_element_set_attribute(
            lxb_dom_interface_element(copy),
            (const lxb_char_t *) INLINE_SVG_NUMBER, 2,
            (const lxb_char_t *) text, (size_t) length);
    }
}

/* What a <use> draws is the <use>. */
static void inline_svg_number_instances(lxb_dom_node_t *clone)
{
    for (lxb_dom_node_t *at = clone; at != NULL;
         at = inline_svg_next_node(clone, at, false)) {
        size_t length = 0;
        const char *number = inline_svg_is_shape(at) ? NULL
            : document_attribute(at, INLINE_SVG_NUMBER, &length);
        if (number == NULL) continue;
        for (lxb_dom_node_t *in = at; in != NULL;
             in = inline_svg_next_node(at, in, false))
            if (in != at && (inline_svg_is_shape(in)
                             || document_attribute(in, INLINE_SVG_NUMBER, NULL)))
                (void) lxb_dom_element_set_attribute(
                    lxb_dom_interface_element(in),
                    (const lxb_char_t *) INLINE_SVG_NUMBER, 2,
                    (const lxb_char_t *) number, length);
    }
}

/* How the drawing of `clone` meets the box layout gives its element, and
   whether scaling it there would not do. */
static ImageSvgBox inline_svg_box(lxb_dom_node_t *clone,
                                  const ComputedStyle *style, bool *redrawn)
{
    size_t length = 0;
    if (document_attribute(clone, "viewBox", &length) != NULL) {
        const char *aspect = document_attribute(
            clone, "preserveAspectRatio", &length);
        *redrawn = aspect != NULL;
        return aspect != NULL && length == 4
            && memcmp(aspect, "none", 4) == 0 ? IMAGE_SVG_BOX_STRETCHED
                                              : IMAGE_SVG_BOX_RATIO;
    }
    bool across = style->has_width
        && (style->width_percent || style->width_offset != 0
            || style->width <= 0 || style->width > 32767);
    bool down = style->has_height
        && (style->height_percent || style->height <= 0
            || style->height > 32767);
    *redrawn = across || down;
    return across || down ? IMAGE_SVG_BOX_FOLLOWED : IMAGE_SVG_BOX_CUT;
}

static bool inline_svg_serialize_expanded(ImageLoadContext *context,
                                          lxb_dom_node_t *node,
                                          const ComputedStyle *root_style,
                                          InlineSvgBuffer *source,
                                          int *out_width, int *out_height)
{
    if (out_width != NULL) *out_width = 0;
    if (out_height != NULL) *out_height = 0;
    if (root_style == NULL) return false;
    InlineSvgReferences table = {
        .budget = context->budget,
        .document = context->document,
        .svg = node,
        .id_visits = &context->images->stats.inline_svg_id_visits
    };
    lxb_dom_node_t *clone = !inline_svg_collect_references(&table) ? NULL
        : lxb_dom_node_clone(node, true);
    InlineSvgStyleChain *chain = clone == NULL ? NULL
        : inline_svg_style_chain_new(context, node, root_style,
                                     table.has_text);
    bool okay = chain != NULL
        && inline_svg_apply_presentation(chain, node, clone, 0);
    if (okay && context->number_svg_shapes)
        inline_svg_number_shapes(node, clone);
    okay = okay && inline_svg_bind_instances(&table, chain, clone)
        && inline_svg_apply_default_viewport(clone, root_style)
        && inline_svg_apply_single_symbol_viewbox(&table, clone, node);
    for (lxb_dom_node_t *at = clone; okay && at != NULL;) {
        if (document_element_name_is(at, "use"))
            at = inline_svg_expand_one_use(&table, clone, at);
        else
            at = inline_svg_next_node(clone, at,
                                      inline_svg_definition_container(at));
    }
    okay = okay && !table.failed;
    if (okay) {
        inline_svg_remove_symbols(clone);
        bool too_many = false;
        okay = !table.left_out
            /* Nothing is left to draw. */
            || image_inline_svg_draws_content(
                   clone, INLINE_SVG_STYLE_NODE_LIMIT, &too_many) || too_many;
        okay = okay && inline_svg_copy_definitions(&table, chain, clone);
    }
    inline_svg_style_chain_free(chain);
    inline_svg_references_free(&table);
    context->svg_lacks_definition = table.lacks_definition;
    if (!okay) {
        if (clone != NULL) lxb_dom_node_destroy_deep(clone);
        return false;
    }
    if (context->number_svg_shapes) inline_svg_number_instances(clone);
    context->svg_box = inline_svg_box(clone, root_style,
                                      &context->svg_redrawn);
    size_t overflow_length = 0;
    const char *overflow = document_attribute(clone, "overflow",
                                              &overflow_length);
    context->svg_open = context->svg_box == IMAGE_SVG_BOX_CUT
        && !root_style->overflow_x_scroll && !root_style->overflow_y_scroll
        && (!root_style->overflow_y_hidden
            || (overflow != NULL && overflow_length == 7
                && memcmp(overflow, "visible", 7) == 0));
    if (context->svg_open
        && !inline_svg_set_attribute(clone, "overflow", "visible"))
        context->svg_open = false;
    inline_svg_strip_non_rendering_attrs(clone);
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
    if (serialized) inline_svg_restore_names(source);
    lxb_dom_node_destroy_deep(clone);
    return serialized;
}

/* NanoSVG deliberately implements a small SVG subset and does not resolve
   the CSS currentColor keyword.  Resolve it to the root SVG's computed color
   before rasterization; this preserves the common inherited icon case while
   keeping the retained raster independent of the stylesheet lifetime. */
static void inline_svg_resolve_current_color(InlineSvgBuffer *buffer,
                                             uint32_t rgba)
{
    if (buffer == NULL || buffer->data == NULL) return;
    static const char keyword[] = "currentColor";
    char replacement[sizeof(keyword)];
    inline_svg_color_text(replacement, sizeof(replacement), rgba);
    size_t length = strlen(replacement);
    size_t read = 0, write = 0;
    while (read < buffer->length) {
        if (buffer->length - read >= sizeof(keyword) - 1u
            && strncasecmp(buffer->data + read, keyword,
                           sizeof(keyword) - 1u) == 0) {
            memcpy(buffer->data + write, replacement, length);
            write += length;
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
    lxb_dom_node_t *nodes[2] = {root->first_child, root};
    while (nodes[0] != NULL && nodes[0]->type != LXB_DOM_NODE_TYPE_ELEMENT)
        nodes[0] = nodes[0]->next;
    output[0] = '\0';
    /* Those of the two elements, and room for one around them. */
    StyleRetainedPresentationValues *levels = nodes[0] == NULL ? NULL
        : budget_alloc_array(context->budget, 3u, sizeof(*levels));
    if (levels == NULL
        || !style_retained_presentation_values(
               context->stylesheet, nodes[0], &levels[0])
        || !style_retained_presentation_values(
               context->stylesheet, root, &levels[1])
        || !inline_svg_inherit_presentation(context, root, &levels[1],
                                            &levels[2])) {
        budget_free(context->budget, levels);
        return 0;
    }
    size_t used = 0;
    for (size_t i = 0; i < STYLE_RETAINED_PRESENTATION_INHERITED; i++) {
        const char *name = style_retained_presentation_name(i);
        char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
        value[0] = '\0';
        for (size_t level = 0; level < 2u && value[0] == '\0'; level++) {
            size_t length = 0;
            const char *text = levels[level].values[i];
            if ((levels[level].present_mask & (UINT32_C(1) << i)) == 0) {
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
    budget_free(context->budget, levels);
    return used;
}

/* Where a <use> of another file takes its artwork from: that file, or the
   markup an earlier use of the same symbol kept, which can be colored again
   for this one without another request. */
typedef struct {
    const char *data;
    size_t length;
    bool symbol;
    bool cross_origin;
} ExternalSvgArt;

/* In such markup these stand before and after the symbol's own attributes. */
static const char external_svg_own_start[] = " data-own=\"\"";
static const char external_svg_own_end[] = " data-end=\"\"";

static size_t external_svg_find(const ExternalSvgArt *art, size_t at,
                                const char *wanted)
{
    size_t length = strlen(wanted);
    for (; at + length <= art->length; at++)
        if (memcmp(art->data + at, wanted, length) == 0) return at;
    return SIZE_MAX;
}

static bool external_svg_kept_bounds(const ExternalSvgArt *art,
                                     size_t *attributes_start,
                                     size_t *attributes_end,
                                     size_t *open_end, size_t *close_start)
{
    size_t own = external_svg_find(art, 0, external_svg_own_start);
    if (own == SIZE_MAX) return false;
    *attributes_start = own + sizeof(external_svg_own_start) - 1u;
    *attributes_end = external_svg_find(art, *attributes_start,
                                        external_svg_own_end);
    if (*attributes_end == SIZE_MAX) return false;
    *open_end = external_svg_find(art, *attributes_end, ">");
    if (*open_end == SIZE_MAX || art->length < *open_end + 7u) return false;
    *close_start = art->length - 6u;
    return true;
}

static bool external_svg_materialize_symbol(
    ImageLoadContext *context, lxb_dom_node_t *node,
    const ExternalSvgArt *art, InlineSvgBuffer *output)
{
    size_t href_length = 0;
    const char *href = inline_svg_external_use_href(node, &href_length);
    if (href == NULL || art->data == NULL) return false;
    size_t fragment = href_length;
    while (fragment != 0 && href[fragment - 1] != '#') fragment--;
    if (fragment == 0 || fragment == href_length) return false;
    size_t attributes_start = 0, attributes_end = 0, open_end = 0;
    size_t close_start = 0;
    if (art->symbol) {
        if (!external_svg_kept_bounds(art, &attributes_start, &attributes_end,
                                      &open_end, &close_start)) return false;
    } else {
        if (!external_svg_symbol_bounds(
                art->data, art->length, context->external_svg_symbols,
                href + fragment,
                href_length - fragment, &attributes_start, &open_end,
                &close_start)) return false;
        attributes_end = open_end;
    }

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
    size_t attributes_length = attributes_end - attributes_start;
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
    for (size_t i = attributes_start; i + 8u < attributes_end; i++) {
        if (strncasecmp(art->data + i, "viewBox=", 8) != 0) continue;
        snprintf(size, sizeof(size), " width=\"%d\" height=\"%d\"",
                 width, height);
        break;
    }
    char color[10];
    inline_svg_color_text(color, sizeof(color), inline_svg_style_rgba(&style));
    int prefix = snprintf(
        output->data, capacity,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" "
        "height=\"%d\" color=\"%s\"%s%s%.*s%s%s>",
        width, height, color, inherited, external_svg_own_start,
        (int) attributes_length, art->data + attributes_start,
        external_svg_own_end, size);
    if (prefix < 0 || (size_t) prefix >= capacity
        || content_length > capacity - (size_t) prefix - 7u) {
        budget_free(context->budget, output->data);
        memset(output, 0, sizeof(*output));
        return false;
    }
    memcpy(output->data + prefix, art->data + content_start,
           content_length);
    output->length = (size_t) prefix + content_length;
    memcpy(output->data + output->length, "</svg>", 7u);
    output->length += 6u;
    return true;
}

/* The markup kept for a use of the same symbol, in this table or in the one
   a refresh replaces. */
static bool external_svg_kept_art(const ImageLoadContext *context,
                                  uint64_t source_hash, ExternalSvgArt *art)
{
    const ImageResources *tables[] = {context->images,
                                      context->refresh_previous};
    for (size_t t = 0; t < 2u; t++) {
        for (size_t i = 0; tables[t] != NULL && i < tables[t]->count; i++) {
            const ImageResource *item = &tables[t]->items[i];
            if (item->source_hash != source_hash || item->encoded == NULL
                || (item->retarget_flags & IMAGE_RETARGET_VECTOR) == 0
                || item->is_mask || item->is_background || item->node == NULL
                || !document_node_is_tag(item->node, LXB_TAG_SVG)) continue;
            *art = (ExternalSvgArt) {
                .data = (const char *) item->encoded,
                .length = item->encoded_length,
                .symbol = true, .cross_origin = item->cross_origin
            };
            size_t start, end, open_end, close_start;
            if (external_svg_kept_bounds(art, &start, &end, &open_end,
                                         &close_start)) return true;
        }
    }
    return false;
}
