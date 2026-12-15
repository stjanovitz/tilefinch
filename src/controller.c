#include "tilefinch/controller.h"

#include "tilefinch/fetch.h"
#include "tilefinch/file_download.h"
#include "tilefinch/media_candidates.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/platform.h"
#include "tilefinch/text_encoding.h"
#include "tilefinch/url.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <lexbor/dom/interfaces/element.h>
#include <lexbor/dom/interfaces/character_data.h>
#include <lexbor/dom/interfaces/node.h>

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_NAVIGATION, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_NAVIGATION, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_NAVIGATION, (p), (s))

#define CONTROLLER_DEFAULT_VIEWPORT_HEIGHT 272
#define CONTROLLER_DEFAULT_FOCUS_MARGIN 16
#define CONTROLLER_PAGE_OBSTRUCTION_SCAN 4096u
#define CONTROLLER_FORM_NODE_LIMIT 65536u
#define CONTROLLER_FORM_BOUNDARY_LENGTH 32u

static bool controller_set_scroll(BrowserController *controller, int scroll_y,
                                  int viewport_height);
static ControllerActivationOutcome controller_dispatch_activation(
    BrowserController *controller, lxb_dom_node_t *node, bool enter_key);

static int controller_add_coordinate(int value, int delta)
{
    if (delta > 0 && value > INT_MAX - delta) return INT_MAX;
    if (delta < 0 && value < INT_MIN - delta) return INT_MIN;
    return value + delta;
}

/* What fixed_region_offset's index counts: a link region, a control
   region (callers pass their bool control flag) or a draw command. */
enum {
    FIXED_REGION_LINK = 0,
    FIXED_REGION_CONTROL = 1,
    FIXED_REGION_COMMAND = 2
};

static bool fixed_region_offset(const LayoutDocument *layout, unsigned kind,
                                size_t index, int viewport_height,
                                int scroll_y, int *dy)
{
    if (layout == NULL || dy == NULL || viewport_height <= 0) return false;
    const FixedRange *owner = NULL;
    size_t owner_index = SIZE_MAX;
    size_t owner_span = SIZE_MAX;
    for (size_t at = 0; at < layout->fixed_count; at++) {
        const FixedRange *range = &layout->fixed_ranges[at];
        size_t start = kind == FIXED_REGION_COMMAND ? range->command_start
            : kind == FIXED_REGION_CONTROL ? range->control_start
                                           : range->link_start;
        size_t end = kind == FIXED_REGION_COMMAND ? range->command_end
            : kind == FIXED_REGION_CONTROL ? range->control_end
                                           : range->link_end;
        if (index < start || index >= end) continue;
        size_t span = range->command_end >= range->command_start
            ? range->command_end - range->command_start : SIZE_MAX;
        if (owner == NULL || span < owner_span
            || (span == owner_span && at < owner_index)) {
            owner = range;
            owner_index = at;
            owner_span = span;
        }
    }
    if (owner == NULL) return false;
    /* A fixed descendant of a bounded scroll scene becomes ordinary
       document geometry once that scene has left the viewport.  Select its
       paint-owning range before applying this boundary: falling through to
       an overlapping outer range would pin an invisible retired control. */
    if (owner->scroll_end != INT_MAX
        && scroll_y >= owner->scroll_end) return false;
    int target_y = owner->from_bottom
                   ? viewport_height - owner->inset - owner->height
                   : owner->inset;
    *dy = target_y - owner->origin_y;
    return true;
}

static size_t focus_count(const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL
        || !controller->navigation->page.loaded) return 0;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    return layout->link_count + layout->control_count;
}

static bool attribute_is(lxb_dom_node_t *node, const char *name,
                         const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    return value != NULL && strlen(wanted) == length
           && strncasecmp(value, wanted, length) == 0;
}

static bool has_attribute(lxb_dom_node_t *node, const char *name)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
           && lxb_dom_element_has_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) name, strlen(name));
}

static bool controller_is_declared_media_card(
    const BrowserController *controller, const lxb_dom_node_t *node)
{
    return controller != NULL && controller->navigation != NULL
        && document_is_declared_video_card(
            &controller->navigation->page.document, node);
}

#define node_descends_from document_node_within

static lxb_dom_node_t *controller_native_basic_root(
    const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return NULL;
    const NavigationPage *page = &controller->navigation->page;
    if (page->reader_root_kind != READER_PAGE_BASIC) return NULL;
    if (page->runtime != NULL) {
        return page->reader_root_handle == 0 ? NULL
            : script_runtime_node_handle_resolve_connected(
                  page->runtime, page->reader_root_handle);
    }
    /* A nonzero handle means a live realm owned the provenance snapshot.
       Once that realm is retired, fail closed rather than dereferencing a
       raw pointer that author script may previously have reclaimed. */
    return page->reader_root_handle == 0 ? page->reader_root : NULL;
}

static bool controller_node_in_native_basic_root(
    const BrowserController *controller, lxb_dom_node_t *node)
{
    lxb_dom_node_t *root = controller_native_basic_root(controller);
    if (root == NULL || node == NULL) return false;
    size_t depth = 0;
    for (lxb_dom_node_t *at = node;
         at != NULL && depth++ <= 512u; at = at->parent) {
        if (at == root) return true;
    }
    return false;
}

static long controller_node_snapshot_handle(
    const BrowserController *controller, lxb_dom_node_t *node)
{
    ScriptRuntime *runtime = controller == NULL
        || controller->navigation == NULL
        ? NULL : controller->navigation->page.runtime;
    return runtime == NULL || node == NULL ? 0
        : script_runtime_node_weak_handle(runtime, node);
}

static lxb_dom_node_t *controller_node_snapshot_resolve(
    const BrowserController *controller, long handle,
    lxb_dom_node_t *runtime_free_node)
{
    ScriptRuntime *runtime = controller == NULL
        || controller->navigation == NULL
        ? NULL : controller->navigation->page.runtime;
    if (runtime != NULL) {
        return handle == 0 ? NULL
            : script_runtime_node_handle_resolve_connected(runtime, handle);
    }
    /* A nonzero handle proves that this pointer crossed an author callback.
       If that realm retired during the callback, its raw node is no longer a
       safe fallback. */
    return handle == 0 ? runtime_free_node : NULL;
}

static bool controller_form_method_is_get(lxb_dom_node_t *form)
{
    size_t length = 0;
    const char *value = document_attribute(form, "method", &length);
    if (value == NULL || length == 0) return true;
    while (length != 0 && isspace((unsigned char) *value)) {
        value++;
        length--;
    }
    while (length != 0
           && isspace((unsigned char) value[length - 1u])) length--;
    return length == 3u && strncasecmp(value, "get", 3u) == 0;
}

static bool node_effectively_disabled(lxb_dom_node_t *node)
{
    if (has_attribute(node, "disabled")) return true;
    if (document_element_name_is(node, "option")) {
        for (lxb_dom_node_t *at = node->parent; at != NULL;
             at = at->parent) {
            if ((document_element_name_is(at, "optgroup")
                 || document_element_name_is(at, "select"))
                && has_attribute(at, "disabled")) return true;
            if (document_element_name_is(at, "select")) break;
        }
    }
    for (lxb_dom_node_t *at = node == NULL ? NULL : node->parent;
         at != NULL; at = at->parent) {
        if (!document_element_name_is(at, "fieldset") || !has_attribute(at, "disabled")) {
            continue;
        }
        lxb_dom_node_t *legend = NULL;
        for (lxb_dom_node_t *child = at->first_child; child != NULL;
             child = child->next) {
            if (document_element_name_is(child, "legend")) { legend = child; break; }
        }
        if (legend != NULL && node_descends_from(node, legend)) continue;
        return true;
    }
    return false;
}

/* Form entry list being written. Past `capacity` it stops storing and
   keeps counting, so one pass learns the size a spilled body needs. */
typedef struct {
    char *output;
    size_t capacity;
    size_t length;
    bool overflowed;
    bool failed;
    bool plain_text;
    const char *boundary;
} FormBodyWriter;

static void form_body_put(FormBodyWriter *writer, const char *bytes,
                          size_t count)
{
    if (writer->failed) return;
    if (count > NAVIGATION_FORM_BODY_LIMIT - writer->length) {
        writer->failed = true;
        return;
    }
    if (!writer->overflowed && count < writer->capacity - writer->length) {
        memcpy(writer->output + writer->length, bytes, count);
        writer->output[writer->length + count] = '\0';
    } else {
        writer->overflowed = true;
    }
    writer->length += count;
}

static void form_body_put_encoded(FormBodyWriter *writer, const char *text,
                                  size_t length)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < length && !writer->failed; i++) {
        unsigned char value = (unsigned char) text[i];
        if (value == '\r' || value == '\n') {
            if (value == '\r' && i + 1u < length && text[i + 1u] == '\n')
                i++;
            if (writer->plain_text) form_body_put(writer, "\r\n", 2);
            else form_body_put(writer, "%0D%0A", 6);
            continue;
        }
        bool plain = (value >= 'a' && value <= 'z')
                     || (value >= 'A' && value <= 'Z')
                     || (value >= '0' && value <= '9')
                     || value == '-' || value == '_' || value == '.'
                     || value == '*';
        if (plain || writer->plain_text) {
            form_body_put(writer, (const char *) &value, 1);
        } else if (value == ' ') {
            form_body_put(writer, "+", 1);
        } else {
            char escaped[3] = { '%', hex[value >> 4], hex[value & 15u] };
            form_body_put(writer, escaped, sizeof(escaped));
        }
    }
}

static void append_form_pair(FormBodyWriter *writer,
                             const char *name, size_t name_length,
                             const char *value, size_t value_length)
{
    if (writer->boundary != NULL) {
        /* Reject an ambiguous delimiter even if the platform RNG produced
           the same token as one of the fields. Check before writing. */
        if (value_length > NAVIGATION_FORM_BODY_LIMIT
            || name_length > NAVIGATION_FORM_BODY_LIMIT) {
            writer->failed = true;
            return;
        }
        for (size_t i = 0; value_length >= CONTROLLER_FORM_BOUNDARY_LENGTH
             && i <= value_length - CONTROLLER_FORM_BOUNDARY_LENGTH; i++) {
            if (value[i] == writer->boundary[0]
                && memcmp(value + i, writer->boundary,
                          CONTROLLER_FORM_BOUNDARY_LENGTH) == 0) {
                writer->failed = true;
                return;
            }
        }
        form_body_put(writer, "--", 2u);
        form_body_put(writer, writer->boundary, CONTROLLER_FORM_BOUNDARY_LENGTH);
        static const char disposition[] =
            "\r\nContent-Disposition: form-data; name=\"";
        form_body_put(writer, disposition, sizeof(disposition) - 1u);
        for (size_t i = 0; i < name_length && !writer->failed; i++) {
            if (name[i] == '\r' || name[i] == '\n') {
                if (name[i] == '\r' && i + 1u < name_length && name[i + 1u] == '\n')
                    i++;
                form_body_put(writer, "%0D%0A", 6u);
            } else if (name[i] == '"') {
                form_body_put(writer, "%22", 3u);
            } else form_body_put(writer, name + i, 1u);
        }
        form_body_put(writer, "\"\r\n\r\n", 5u);
        form_body_put_encoded(writer, value, value_length);
        form_body_put(writer, "\r\n", 2u);
        return;
    }
    if (writer->length != 0 && !writer->plain_text)
        form_body_put(writer, "&", 1);
    form_body_put_encoded(writer, name, name_length);
    form_body_put(writer, "=", 1);
    form_body_put_encoded(writer, value, value_length);
    if (writer->plain_text) form_body_put(writer, "\r\n", 2);
}

static lxb_dom_node_t *form_tree_next(lxb_dom_node_t *at,
                                      lxb_dom_node_t *root, bool skip)
{
    if (!skip && !document_node_is_shadow_carrier(at)
        && at->first_child != NULL) return at->first_child;
    while (at != root && at->next == NULL) at = at->parent;
    return at == root ? NULL : at->next;
}

static void append_form_control_value(FormBodyWriter *writer,
                                      lxb_dom_node_t *node,
                                      const char *name, size_t name_length,
                                      const char *value, size_t length)
{
    lxb_char_t *allocated = NULL;
    if (value == NULL) {
        allocated = lxb_dom_node_text_content(node, &length);
        value = (const char *) allocated;
    }
    if (value == NULL) writer->failed = true;
    else append_form_pair(writer, name, name_length, value, length);
    if (allocated != NULL)
        lxb_dom_document_destroy_text(node->owner_document, allocated);
}

static void append_form_option(FormBodyWriter *writer, lxb_dom_node_t *option,
                               const char *name, size_t name_length)
{
    size_t length = 0;
    const char *value = document_attribute(option, "value", &length);
    append_form_control_value(writer, option, name, name_length, value, length);
}

static void serialize_form_select(lxb_dom_node_t *select,
                                   const char *name, size_t name_length,
                                   FormBodyWriter *writer)
{
    if (!has_attribute(select, "multiple")) {
        lxb_dom_node_t *option = document_selected_option(select);
        if (option && !node_effectively_disabled(option))
            append_form_option(writer, option, name, name_length);
        return;
    }
    size_t visited = 0;
    for (lxb_dom_node_t *at = select->first_child; at && !writer->failed;
         at = form_tree_next(at, select, document_element_name_is(at, "select"))) {
        if (visited++ == CONTROLLER_FORM_NODE_LIMIT) {
            writer->failed = true;
            return;
        }
        if (document_element_name_is(at, "option") && document_option_selected(at)
            && !node_effectively_disabled(at)) append_form_option(writer, at, name, name_length);
    }
}

static lxb_dom_node_t *form_owner(lxb_dom_node_t *node);
static lxb_dom_node_t *form_tree_find_id(lxb_dom_node_t *root,
                                        const char *id, size_t length);

static lxb_dom_node_t *form_tree_root(lxb_dom_node_t *node)
{
    for (size_t depth = 0; depth < 256u; depth++) {
        if (node->parent == NULL || document_node_is_shadow_carrier(node))
            return node;
        node = node->parent;
    }
    return NULL;
}

static bool form_control_has_owner(lxb_dom_node_t *control,
                                   lxb_dom_node_t *form,
                                   const char *explicit_id, size_t id_length)
{
    size_t length = 0;
    const char *id = document_attribute(control, "form", &length);
    if (id != NULL)
        return explicit_id != NULL && length == id_length
            && memcmp(id, explicit_id, length) == 0;
    return form_owner(control) == form;
}

static const char *form_explicit_owner_id(lxb_dom_node_t *form,
                                          lxb_dom_node_t *root, size_t *length)
{
    if (root->type != LXB_DOM_NODE_TYPE_DOCUMENT
        && !document_node_is_shadow_carrier(root)) return NULL;
    const char *id = document_attribute(form, "id", length);
    return id != NULL && *length != 0
        && form_tree_find_id(root, id, *length) == form ? id : NULL;
}

static void serialize_form_controls(lxb_dom_node_t *form, bool native_basic,
                                    lxb_dom_node_t *submitter,
                                    FormBodyWriter *writer)
{
    lxb_dom_node_t *root = form_tree_root(form);
    if (root == NULL) {
        writer->failed = true;
        return;
    }
    size_t id_length = 0;
    const char *id = form_explicit_owner_id(form, root, &id_length);
    if (native_basic) root = form;
    size_t visited = 0;
    for (lxb_dom_node_t *at = root->first_child; at != NULL && !writer->failed;
         at = form_tree_next(at, root, false)) {
        if (visited++ == CONTROLLER_FORM_NODE_LIMIT) {
            writer->failed = true;
            return;
        }
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            bool input = document_element_name_is(at, "input");
            bool textarea = document_element_name_is(at, "textarea");
            bool select = document_element_name_is(at, "select");
            bool button = document_element_name_is(at, "button");
            size_t name_length = 0;
            const char *name = (input || textarea || select || button)
                ? document_attribute(at, "name", &name_length) : NULL;
            if (name == NULL || name_length == 0
                || !form_control_has_owner(at, form, id, id_length)
                || node_effectively_disabled(at)) continue;
            bool successful = true;
            if (input && (attribute_is(at, "type", "checkbox")
                          || attribute_is(at, "type", "radio"))
                && !document_control_checked(at)) successful = false;
            if (input && (attribute_is(at, "type", "submit")
                          || attribute_is(at, "type", "button")
                          || attribute_is(at, "type", "reset")
                          || attribute_is(at, "type", "image"))) {
                successful = successful && at == submitter
                             && attribute_is(at, "type", "submit");
            }
            if (button) successful = successful && at == submitter
                                      && !attribute_is(at, "type", "button")
                                      && !attribute_is(at, "type", "reset");
            const char *value = NULL;
            size_t value_length = 0;
            if (successful) {
                if (textarea) {
                    value = document_control_value(at, &value_length);
                    append_form_control_value(
                        writer, at, name, name_length, value, value_length);
                } else if (select) {
                    serialize_form_select(at, name, name_length, writer);
                } else if (input && attribute_is(at, "type", "file")) {
                    if (writer->boundary != NULL) writer->failed = true;
                    else append_form_pair(writer, name, name_length, "", 0);
                } else {
                    value = input
                        ? document_control_value(at, &value_length) : NULL;
                    if (value == NULL) {
                        value = document_attribute(
                            at, "value", &value_length);
                    }
                    if (value == NULL && input
                        && (attribute_is(at, "type", "checkbox")
                            || attribute_is(at, "type", "radio"))) {
                        value = "on"; value_length = 2;
                    }
                    if (value == NULL) { value = ""; value_length = 0; }
                    append_form_pair(writer, name, name_length,
                                     value, value_length);
                }
            }
        }
    }
}

static void serialize_form(lxb_dom_node_t *form, lxb_dom_node_t *submitter,
                           bool native_basic,
                           FormBodyWriter *writer)
{
    serialize_form_controls(form, native_basic, submitter, writer);
    if (writer->boundary != NULL) {
        form_body_put(writer, "--", 2u);
        form_body_put(writer, writer->boundary, CONTROLLER_FORM_BOUNDARY_LENGTH);
        form_body_put(writer, "--\r\n", 4u);
    }
}

/* Hands a Budget-owned body to the session and points the action at it: the
   action is a value the frontend holds across Wi-Fi association, and tokens
   of several KiB do not fit its inline buffer. */
static void controller_action_adopt_body(NavigationSession *navigation,
                                         ControllerAction *action,
                                         char *body, size_t length)
{
    budget_free(navigation->budget, navigation->form_submission_body);
    navigation->form_submission_body = body;
    action->body[0] = '\0';
    action->body_length = length;
    action->external_body = body;
}

/* Serializes the form's controls from the DOM: inline when they fit, else in
   a second pass into storage the first pass measured. False only when the
   body is over the limit every form submission shares, or memory ran out. */
static bool controller_serialize_form_body(NavigationSession *navigation,
                                           lxb_dom_node_t *form,
                                           lxb_dom_node_t *submitter,
                                           ControllerAction *action,
                                           bool native_basic,
                                           bool plain_text,
                                           const char *boundary)
{
    FormBodyWriter writer = {
        .output = action->body, .capacity = sizeof(action->body),
        .plain_text = plain_text || boundary != NULL, .boundary = boundary
    };
    action->body[0] = '\0';
    serialize_form(form, submitter, native_basic, &writer);
    if (writer.failed) return false;
    if (!writer.overflowed) {
        action->body_length = writer.length;
        return true;
    }
    action->body[0] = '\0';
    size_t length = writer.length;
    char *body = budget_malloc_category(
        navigation->budget, BUDGET_CATEGORY_NAVIGATION, length + 1u);
    if (body == NULL) return false;
    writer = (FormBodyWriter) {
        .output = body, .capacity = length + 1u,
        .plain_text = plain_text || boundary != NULL, .boundary = boundary
    };
    body[0] = '\0';
    serialize_form(form, submitter, native_basic, &writer);
    if (writer.failed || writer.overflowed || writer.length != length) {
        budget_free(navigation->budget, body);
        return false;
    }
    controller_action_adopt_body(navigation, action, body, length);
    return true;
}

static lxb_dom_node_t *form_owner(lxb_dom_node_t *node)
{
    if (node == NULL) return NULL;
    size_t length = 0;
    const char *id = document_attribute(node, "form", &length);
    if (id != NULL) {
        /* An explicit association is resolved in the control's tree, not
           by ancestry. Walk only for that uncommon case. The submission
           sink must recheck ownership after author callbacks can move
           the control or change its form attribute. */
        lxb_dom_node_t *root = form_tree_root(node);
        if (root == NULL) return NULL;
        if (root->type == LXB_DOM_NODE_TYPE_DOCUMENT
            || document_node_is_shadow_carrier(root)) {
            if (length == 0) return NULL;
            lxb_dom_node_t *owner = form_tree_find_id(root, id, length);
            return document_element_name_is(owner, "form") ? owner : NULL;
        }
    }
    lxb_dom_node_t *parser_owner = document_control_parser_form_owner(node);
    if (parser_owner != NULL) return parser_owner;
    for (lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (document_element_name_is(at, "form")) return at;
        if (document_node_is_shadow_carrier(at)) break;
    }
    return NULL;
}

lxb_dom_node_t *controller_control_form_owner(lxb_dom_node_t *node)
{
    return form_owner(node);
}

static lxb_dom_node_t *form_tree_find_id(lxb_dom_node_t *root,
                                        const char *id, size_t length)
{
    size_t visited = 0;
    for (lxb_dom_node_t *at = root->first_child;
         at != NULL && visited++ < CONTROLLER_FORM_NODE_LIMIT;
         at = form_tree_next(at, root, false)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || document_node_is_shadow_carrier(at)) continue;
        size_t size = 0;
        const char *value = document_attribute(at, "id", &size);
        if (value != NULL && size == length && memcmp(value, id, size) == 0)
            return at;
    }
    return NULL;
}

static bool input_blocks_implicit_submission(lxb_dom_node_t *node)
{
    if (!document_element_name_is(node, "input")) return false;
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    if (type == NULL || length == 0) return true;
    static const char *const blocking_types[] = {
        "text", "search", "tel", "url", "email", "password",
        "date", "month", "week", "time", "datetime-local", "number"
    };
    for (size_t i = 0;
         i < sizeof(blocking_types) / sizeof(blocking_types[0]); i++) {
        if (strlen(blocking_types[i]) == length
            && strncasecmp(type, blocking_types[i], length) == 0) {
            return true;
        }
    }
    return false;
}

static bool node_is_submit_button(lxb_dom_node_t *node)
{
    return (document_element_name_is(node, "button")
            && !attribute_is(node, "type", "button")
            && !attribute_is(node, "type", "reset"))
           || (document_element_name_is(node, "input")
               && (attribute_is(node, "type", "submit")
                   || attribute_is(node, "type", "image")));
}

static bool media_type_is(const char *type, size_t length, const char *name)
{
    size_t name_length = strlen(name);
    if (length < name_length
        || strncasecmp(type, name, name_length) != 0) return false;
    if (length == name_length) return true;
    unsigned char next = (unsigned char) type[name_length];
    return next == ';' || isspace(next);
}

/* MP4, and for audio also MPEG audio (MP3, media_mp3.c). */
static bool media_type_supported(lxb_dom_node_t *node, bool audio_only)
{
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    if (type == NULL || length == 0) return true;
    if (!audio_only) return media_type_is(type, length, "video/mp4");
    return media_type_is(type, length, "audio/mp4")
        || media_type_is(type, length, "audio/mpeg")
        || media_type_is(type, length, "audio/mp3");
}

/* The quality a <source> declares through the attributes players commonly
   use for rendition menus, or 0. */
static unsigned media_source_quality(lxb_dom_node_t *source)
{
    static const char *const hints[] = {
        "size", "res", "data-res", "data-quality", "label", "height"
    };
    for (size_t i = 0; i < sizeof(hints) / sizeof(hints[0]); i++) {
        size_t length = 0;
        const char *value = document_attribute(source, hints[i], &length);
        unsigned quality = value == NULL ? 0
            : media_candidate_quality_label(value, length);
        if (quality != 0) return quality;
    }
    return 0;
}

#define MEDIA_SOURCE_SCAN_LIMIT 16u

/* The element's own media references in the order to try them: its src
   attribute alone when present, otherwise the supported <source> children
   whose media query matches, ranked by the discovery quality policy (a
   stable sort, so sources without hints keep document order). Returns the
   number of nodes written; each carries the reference in its src. */
static size_t media_source_references(
    BrowserController *controller, lxb_dom_node_t *media,
    bool audio_only, lxb_dom_node_t **ranked)
{
    size_t length = 0;
    const char *source = document_attribute(media, "src", &length);
    if (source != NULL && length != 0) {
        ranked[0] = media;
        return 1u;
    }
    unsigned quality[MEDIA_SOURCE_SCAN_LIMIT];
    size_t count = 0;
    unsigned child_elements = 0;
    for (lxb_dom_node_t *child = media == NULL ? NULL : media->first_child;
         child != NULL; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        /* Match the bootstrap's limit. A hostile element may contain the
           document's full node allowance; activation must remain a small,
           deterministic input operation rather than a second DOM walk. */
        if (child_elements++ >= MEDIA_SOURCE_SCAN_LIMIT) break;
        if (!document_element_name_is(child, "source")) continue;
        if (!media_type_supported(child, audio_only)) {
            continue;
        }
        size_t media_length = 0;
        const char *media_query = document_attribute(
            child, "media", &media_length);
        if (media_query != NULL && media_length != 0
            && !stylesheet_media_matches(
                   &controller->navigation->page.stylesheet,
                   media_query, media_length)) continue;
        source = document_attribute(child, "src", &length);
        if (source == NULL || length == 0) continue;
        /* Audio has no renditions to rank: document order. */
        unsigned value = audio_only ? 0 : media_source_quality(child);
        size_t at = count++;
        while (at > 0
               && media_discovery_quality_preferred(value, quality[at - 1u])) {
            ranked[at] = ranked[at - 1u];
            quality[at] = quality[at - 1u];
            at--;
        }
        ranked[at] = child;
        quality[at] = value;
    }
    return count;
}

static void media_credentials_policy(
    lxb_dom_node_t *media, TilefinchRequestMode *mode,
    TilefinchCredentialsMode *credentials)
{
    TilefinchCorsSettings settings = document_cors_settings(media);
    bool cors = settings != TILEFINCH_CORS_SETTINGS_NONE;
    *mode = cors ? TILEFINCH_REQUEST_MODE_CORS : TILEFINCH_REQUEST_MODE_NO_CORS;
    *credentials = tilefinch_cors_settings_credentials(settings, cors);
}

/* ControllerAction already owns a bounded body scratch area; media
   actions never carry a form body. Its first half holds the reference being
   resolved, and its second half collects the further renditions, which move
   to the start of body (body_length bytes, media_candidates format) before
   the action is returned. This keeps a second 2 KiB frame off the
   activation hot path on Allegrex. */
#define MEDIA_ACTION_SCRATCH (sizeof(((ControllerAction *) 0)->body) / 2u)

_Static_assert(sizeof(((ControllerAction *) 0)->body) - MEDIA_ACTION_SCRATCH
                   >= MEDIA_CANDIDATE_PACKED_CAPACITY
               && MEDIA_ACTION_SCRATCH >= NAVIGATION_URL_LIMIT,
               "media action scratch must hold a reference and the renditions");

typedef struct {
    ControllerAction *action;
    const char *base;
    const TilefinchContentSecurityPolicy *policy;
    char *packed;
    size_t packed_length;
    bool found;
} MediaCandidateBuild;

/* Resolves one reference (already NUL-terminated in the action's scratch)
   and makes it the first candidate, or appends it to the further ones. A
   WebM first candidate gives way to the next playable one: the native route
   cannot play it, but a page offering only WebM still reports why. */
static void media_candidate_add(
    MediaCandidateBuild *build, size_t length, MediaDiscoveryKind kind)
{
    ControllerAction *action = build->action;
    if (length == 0 || length >= NAVIGATION_URL_LIMIT) return;
    char *entry = build->packed + build->packed_length;
    size_t room = MEDIA_CANDIDATE_PACKED_CAPACITY - build->packed_length;
    char *url = build->found ? entry + 1 : action->url;
    size_t url_capacity = !build->found ? sizeof(action->url)
        : room > 2u ? room - 1u : 0;
    if (url_capacity == 0) return;
    if (!fetch_resolve_url(build->base, action->body, url, url_capacity)
        || !tilefinch_csp_allows_request(
               build->policy, TILEFINCH_DESTINATION_MEDIA, url)) {
        url[0] = '\0';
        return;
    }
    if (kind == MEDIA_DISCOVERY_NONE)
        kind = media_discovery_reference_kind(url, strlen(url));
    if (!build->found) {
        action->media_kind = kind;
        build->found = true;
    } else if (action->media_kind == MEDIA_DISCOVERY_WEBM) {
        if (kind != MEDIA_DISCOVERY_WEBM) {
            memcpy(action->url, url, strlen(url) + 1u);
            action->media_kind = kind;
        }
    } else {
        entry[0] = (char) ('0' + kind);
        (void) media_candidates_commit(
            build->packed, MEDIA_CANDIDATE_PACKED_CAPACITY,
            &build->packed_length, action->url);
    }
}

static void media_candidate_add_reference(
    MediaCandidateBuild *build, const char *reference, size_t length,
    MediaDiscoveryKind kind)
{
    if (reference == NULL || length == 0 || length >= MEDIA_ACTION_SCRATCH)
        return;
    memmove(build->action->body, reference, length);
    build->action->body[length] = '\0';
    media_candidate_add(build, length, kind);
}

/* The page's discovered candidate, then its best HLS reference when the
   winner is a direct MP4: a stream can offer a rendition the file lacks.
   Kept out of line so its second URL buffer lives only for the scan. */
static TILEFINCH_OUT_OF_LINE bool media_candidate_add_discovered(
    MediaCandidateBuild *build, const PocDocument *document,
    lxb_dom_node_t *media)
{
    char streaming[NAVIGATION_URL_LIMIT];
    MediaDiscoveryResult discovery = {0};
    if (!media_discover_document_candidates(
            document, build->base, media, build->action->body,
            MEDIA_ACTION_SCRATCH, streaming, sizeof(streaming),
            &discovery)) return false;
    if (discovery.kind == MEDIA_DISCOVERY_DRM) return true;
    media_candidate_add(build, strlen(build->action->body), discovery.kind);
    media_candidate_add_reference(
        build, streaming, strlen(streaming), MEDIA_DISCOVERY_HLS);
    return false;
}

/* Nothing on the page plays, but it declares a player page: Play opens
   that page (an http(s) document other than this one) to play from. */
static TILEFINCH_OUT_OF_LINE bool controller_build_embed_hop_action(
    BrowserController *controller, const char *base, ControllerAction *action)
{
    const MediaDeclaredVideo *declared = media_declared_video_or_embed_cached(
        &controller->navigation->page.document);
    if (declared == NULL || declared->embed_url[0] == '\0'
        || !fetch_resolve_url(base, declared->embed_url, action->url,
                              sizeof(action->url))
        || (strncasecmp(action->url, "https://", 8u) != 0
            && strncasecmp(action->url, "http://", 7u) != 0)
        || strcmp(action->url, base) == 0
        || navigation_url_is_same_document(
               controller->navigation, action->url)) {
        action->url[0] = '\0';
        return false;
    }
    snprintf(action->method, sizeof(action->method), "%s", "GET");
    action->content_type[0] = '\0';
    action->navigation_source = CONTROLLER_NAVIGATION_USER;
    action->media_kind = MEDIA_DISCOVERY_NONE;
    action->embed_hop = true;
    action->type = CONTROLLER_ACTION_NAVIGATE;
    return true;
}

bool controller_build_embed_media_action(
    BrowserController *controller, ControllerAction *action)
{
    if (controller == NULL || controller->navigation == NULL
        || action == NULL) return false;
    const NavigationEntry *current = navigation_current(
        controller->navigation);
    if (current == NULL) return false;
    memset(action, 0, sizeof(*action));
    MediaCandidateBuild build = {
        .action = action,
        .base = current->url,
        .policy = &controller->navigation->page.document
                       .content_security_policy,
        .packed = action->body + MEDIA_ACTION_SCRATCH
    };
    const PocDocument *document = &controller->navigation->page.document;
    MediaDiscoveryKind kind = MEDIA_DISCOVERY_NONE;
    for (size_t ordinal = 0; media_json_own_candidate(
             document, ordinal, action->body, MEDIA_ACTION_SCRATCH, &kind);
         ordinal++)
        media_candidate_add(&build, strlen(action->body), kind);
    if (!build.found) {
        controller_action_clear_body(action);
        action->url[0] = '\0';
        return false;
    }
    action->media_mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    action->media_credentials = TILEFINCH_CREDENTIALS_INCLUDE;
    controller_action_clear_body(action);
    memmove(action->body, build.packed, build.packed_length);
    action->body_length = build.packed_length;
    action->type = CONTROLLER_ACTION_MEDIA;
    return true;
}

static bool controller_build_media_action(
    BrowserController *controller, lxb_dom_node_t *media,
    ControllerAction *action)
{
    if (controller == NULL || action == NULL) return false;
    bool audio_only = media != NULL && document_element_name_is(media, "audio");
    if (media != NULL && !audio_only && !document_element_name_is(media, "video"))
        return false;
    const NavigationEntry *current = navigation_current(
        controller->navigation);
    const char *base = current == NULL ? NULL : current->url;
    if (base == NULL) return false;
    MediaCandidateBuild build = {
        .action = action,
        .base = base,
        .policy = &controller->navigation->page.document
                       .content_security_policy,
        .packed = action->body + MEDIA_ACTION_SCRATCH
    };
    action->url[0] = '\0';
    action->media_kind = MEDIA_DISCOVERY_NONE;
    /* Candidates in order: the element's own references, then (for video)
       the page's declared VideoObject/og:video URL and the discovered
       candidate. Audio keeps its first source and nothing else. */
    lxb_dom_node_t *ranked[MEDIA_SOURCE_SCAN_LIMIT];
    size_t sources = media == NULL ? 0
        : media_source_references(controller, media, audio_only, ranked);
    for (size_t i = 0; i < sources && !(audio_only && build.found); i++) {
        size_t length = 0;
        const char *reference = document_attribute(
            ranked[i], "src", &length);
        media_candidate_add_reference(
            &build, reference, length, MEDIA_DISCOVERY_NONE);
    }
    if (!audio_only) {
        bool author_source = build.found;
        const PocDocument *document = &controller->navigation->page.document;
        const MediaDeclaredVideo *declared =
            media_declared_video_cached(document);
        /* A declaration only by og:type=video falls back on the page-load
           markup scan, which knows nothing of the activated element; the
           discovered candidate below repeats that scan with it. */
        if (declared != NULL
            && (declared->structured || declared->og_video)) {
            media_candidate_add_reference(
                &build, declared->media_url, strlen(declared->media_url),
                declared->kind);
        }
        /* The declared URL may itself be the discovered candidate; the
           list never repeats a URL. Skip the scan once the list is full. */
        if ((!build.found || media_candidates_count(
                build.packed, build.packed_length)
                < MEDIA_CANDIDATE_ALTERNATE_LIMIT)
            && media_candidate_add_discovered(&build, document, media)
            && !author_source) {
            controller_action_clear_body(action);
            action->url[0] = '\0';
            action->media_kind = MEDIA_DISCOVERY_DRM;
            action->type = CONTROLLER_ACTION_MEDIA;
            return true;
        }
    }
    if (!build.found) {
        controller_action_clear_body(action);
        return !audio_only && controller_build_embed_hop_action(
            controller, base, action);
    }
    action->media_mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    action->media_credentials = TILEFINCH_CREDENTIALS_INCLUDE;
    if (media != NULL) {
        media_credentials_policy(
            media, &action->media_mode, &action->media_credentials);
    }
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    /* Playback and its asynchronous DOM state reports may outlive a page
       wrapper. Pin the handle just as HTMLMediaElement.play() does; terminal
       state delivery releases it, while document teardown remains the bound
       if the user closes the native player first. */
    action->media_node_handle = runtime == NULL || media == NULL ? 0
        : script_runtime_node_handle(runtime, media);
    action->media_audio_only = audio_only;
    action->media_title[0] = '\0';
    size_t title_length = 0;
    const char *title = media == NULL ? NULL
        : document_attribute(media, "title", &title_length);
    if (title != NULL) {
        if (title_length >= sizeof(action->media_title)) {
            title_length = sizeof(action->media_title) - 1u;
            while (title_length > 0
                   && ((unsigned char) title[title_length] & 0xC0u)
                          == 0x80u)
                title_length--;
        }
        memcpy(action->media_title, title, title_length);
        action->media_title[title_length] = '\0';
    }
    controller_action_clear_body(action);
    memmove(action->body, build.packed, build.packed_length);
    action->body_length = build.packed_length;
    action->type = CONTROLLER_ACTION_MEDIA;
    return true;
}

bool controller_build_document_media_action(
    BrowserController *controller, ControllerAction *action)
{
    return controller_build_media_action(controller, NULL, action);
}

static size_t controller_normalize_label(
    const char *source, size_t length, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return 0;
    size_t begin = 0, end = length;
    while (begin < end && isspace((unsigned char) source[begin])) begin++;
    while (end > begin && isspace((unsigned char) source[end - 1u])) end--;
    size_t written = 0;
    bool space = false;
    for (size_t i = begin; i < end && written + 1u < capacity; i++) {
        unsigned char value = (unsigned char) source[i];
        if (isspace(value)) {
            space = written != 0;
            continue;
        }
        if (space && written + 1u < capacity) output[written++] = ' ';
        space = false;
        output[written++] = value < 0x80u
            ? (char) tolower(value) : (char) value;
    }
    output[written] = '\0';
    return written;
}

static size_t controller_bounded_text(
    lxb_dom_node_t *root, char *output, size_t capacity)
{
    if (root == NULL || output == NULL || capacity == 0) return 0;
    size_t written = 0;
    lxb_dom_node_t *node = root->first_child;
    for (size_t visited = 0; node != NULL && visited < 64u; visited++) {
        size_t length = 0;
        const char *text = document_text_data(node, &length);
        if (text != NULL && length != 0) {
            size_t available = capacity - 1u - written;
            size_t admitted = length < available ? length : available;
            memcpy(output + written, text, admitted);
            written += admitted;
            if (written + 1u == capacity) break;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    output[written] = '\0';
    return written;
}

static bool controller_activation_label(
    lxb_dom_node_t *node, char *normalized, size_t capacity,
    const char **association)
{
    if (association != NULL) *association = NULL;
    if (node == NULL || normalized == NULL || capacity < 2u) return false;
    size_t length = 0;
    const char *label = document_attribute(node, "aria-label", &length);
    if (label == NULL || length == 0)
        label = document_attribute(node, "title", &length);
    if ((label == NULL || length == 0) && document_element_name_is(node, "input"))
        label = document_attribute(node, "value", &length);
    char bounded_text[192];
    if (label == NULL || length == 0) {
        length = controller_bounded_text(
            node, bounded_text, sizeof(bounded_text));
        label = bounded_text;
    }
    size_t normalized_length = label == NULL ? 0
        : controller_normalize_label(label, length, normalized, capacity);
    /* Exact visible-control verbs only. This remains deliberately smaller
       than a natural-language keyword matcher: the fallback may start media,
       so ambiguous words such as French `lire` (read/play) are excluded. */
    static const char *const verbs[] = {
        "play", "preview", "listen",
        "reproducir", "reproduzir", "riproduci", "abspielen",
        "écouter", "слушать", "слухати", "nghe",
        "再生", "播放", "재생"
    };
    for (size_t i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++) {
        size_t verb_length = strlen(verbs[i]);
        if (normalized_length < verb_length
            || memcmp(normalized, verbs[i], verb_length) != 0) continue;
        char boundary = normalized[verb_length];
        if (boundary != '\0' && boundary != ' ' && boundary != ':'
            && boundary != '-') continue;
        const char *suffix = normalized + verb_length;
        while (*suffix == ' ' || *suffix == ':' || *suffix == '-') suffix++;
        if (association != NULL && *suffix != '\0') *association = suffix;
        return true;
    }
    return false;
}

static bool controller_node_has_authored_media(lxb_dom_node_t *root)
{
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 64u; visited++) {
        if (document_element_name_is(node, "audio") || document_element_name_is(node, "video")) {
            return true;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    return false;
}

static bool controller_attribute_matches_name(
    lxb_dom_node_t *node, const char *name)
{
    static const char *const attributes[] = {
        "aria-label", "title", "alt"
    };
    char normalized[192];
    for (size_t i = 0; i < sizeof(attributes) / sizeof(attributes[0]); i++) {
        size_t length = 0;
        const char *value = document_attribute(
            node, attributes[i], &length);
        if (value != NULL
            && controller_normalize_label(
                   value, length, normalized, sizeof(normalized)) != 0
            && strcmp(normalized, name) == 0) return true;
    }
    return false;
}

static bool controller_nearby_matches_name(
    lxb_dom_node_t *button, const char *name)
{
    lxb_dom_node_t *root = button;
    for (size_t level = 0; root != NULL && level < 4u;
         level++, root = root->parent) {
        if (root != button
            && (document_element_name_is(root, "body") || document_element_name_is(root, "html"))) {
            break;
        }
        lxb_dom_node_t *node = root;
        for (size_t visited = 0; node != NULL && visited < 64u; visited++) {
            if (node != button && node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && controller_attribute_matches_name(node, name)) return true;
            if (node->first_child != NULL) {
                node = node->first_child;
                continue;
            }
            while (node != root && node->next == NULL) node = node->parent;
            node = node == root ? NULL : node->next;
        }
    }
    return false;
}

static bool controller_nearby_matches_page_url(
    BrowserController *controller, lxb_dom_node_t *button,
    const MediaStructuredAudioCandidate *candidate, ControllerAction *action)
{
    if (controller == NULL || button == NULL || candidate == NULL
        || action == NULL) return false;
    enum { URL_SCRATCH = 1024 };
    char *candidate_raw = action->body;
    char *candidate_resolved = action->body + URL_SCRATCH;
    char *href_raw = action->body + URL_SCRATCH * 2u;
    char *href_resolved = action->body + URL_SCRATCH * 3u;
    if (!media_structured_audio_copy_page_url(
            candidate, candidate_raw, URL_SCRATCH)) return false;
    const NavigationEntry *current = navigation_current(
        controller->navigation);
    if (current == NULL || !fetch_resolve_url(
            current->url, candidate_raw, candidate_resolved,
            URL_SCRATCH)) return false;
    lxb_dom_node_t *root = button;
    for (size_t level = 0; root != NULL && level < 4u;
         level++, root = root->parent) {
        if (root != button
            && (document_element_name_is(root, "body") || document_element_name_is(root, "html"))) {
            break;
        }
        lxb_dom_node_t *node = root;
        for (size_t visited = 0; node != NULL && visited < 64u; visited++) {
            size_t href_length = 0;
            const char *href = node->type == LXB_DOM_NODE_TYPE_ELEMENT
                ? document_attribute(node, "href", &href_length) : NULL;
            if (href != NULL && href_length != 0
                && href_length < URL_SCRATCH) {
                memcpy(href_raw, href, href_length);
                href_raw[href_length] = '\0';
                if (fetch_resolve_url(
                        current->url, href_raw, href_resolved, URL_SCRATCH)
                    && strcmp(candidate_resolved, href_resolved) == 0) {
                    return true;
                }
            }
            if (node->first_child != NULL) {
                node = node->first_child;
                continue;
            }
            while (node != root && node->next == NULL) node = node->parent;
            node = node == root ? NULL : node->next;
        }
    }
    return false;
}

static bool controller_structured_audio_index(
    BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    /* Lexbor reclaims an unretained detached script subtree immediately.
       Rebuild this bounded index at the rare activation boundary so none of
       its compact source spans can outlive author mutation. Keeping the
       scratch in the controller avoids adding about 1 KiB to the PSP input
       stack while still making each use lifetime-local. */
    memset(&controller->structured_audio, 0,
           sizeof(controller->structured_audio));
    (void) media_discover_structured_audio(
        &controller->navigation->page.document,
        &controller->structured_audio);
    return controller->structured_audio.candidate_count != 0;
}

static bool controller_build_structured_audio_action(
    BrowserController *controller, lxb_dom_node_t *node,
    const char *label_association, ControllerAction *action)
{
    if (controller == NULL || node == NULL || action == NULL
        || !controller_structured_audio_index(controller)) return false;
    MediaStructuredAudioIndex *index = &controller->structured_audio;
    size_t selected = SIZE_MAX, matches = 0;
    char candidate_name[192];
    if (index->candidate_count == 1u) {
        selected = 0;
        matches = 1;
    } else {
        for (size_t i = 0; i < index->candidate_count; i++) {
            candidate_name[0] = '\0';
            char normalized[192];
            bool have_name = media_structured_audio_copy_name(
                    &index->candidates[i], candidate_name,
                    sizeof(candidate_name))
                && controller_normalize_label(
                       candidate_name, strlen(candidate_name), normalized,
                       sizeof(normalized)) != 0;
            bool matched = have_name && label_association != NULL
                && strcmp(label_association, normalized) == 0;
            if (!matched && have_name) {
                matched = controller_nearby_matches_name(node, normalized);
            }
            if (!matched) {
                matched = controller_nearby_matches_page_url(
                    controller, node, &index->candidates[i], action);
            }
            if (!matched) continue;
            selected = i;
            matches++;
        }
    }
    if (matches != 1u || selected == SIZE_MAX) {
        controller->structured_audio_ambiguous_rejections++;
        return false;
    }
    if (!media_structured_audio_copy_url(
            &index->candidates[selected], action->body,
            sizeof(action->body))) return false;
    const NavigationEntry *current = navigation_current(
        controller->navigation);
    if (current == NULL || !fetch_resolve_url(
            current->url, action->body, action->url,
            sizeof(action->url))) return false;
    if (!tilefinch_csp_allows_request(
            &controller->navigation->page.document.content_security_policy,
            TILEFINCH_DESTINATION_MEDIA, action->url)) return false;
    action->type = CONTROLLER_ACTION_MEDIA;
    action->media_audio_only = true;
    action->media_title[0] = '\0';
    action->media_node_handle = 0;
    action->media_mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    action->media_credentials = TILEFINCH_CREDENTIALS_INCLUDE;
    action->media_kind = MEDIA_DISCOVERY_AUDIO_MP4;
    action->body[0] = '\0';
    action->body_length = 0;
    controller->structured_audio_matched_activations++;
    return true;
}

static bool controller_try_structured_audio_fallback(
    BrowserController *controller, lxb_dom_node_t *node,
    size_t handlers_before, ControllerAction *action)
{
    if (controller == NULL || node == NULL || action == NULL
        || (!document_element_name_is(node, "button")
            && !(document_element_name_is(node, "input")
                 && attribute_is(node, "type", "button")))
        || node_effectively_disabled(node)
        || (node_is_submit_button(node) && form_owner(node) != NULL)
        || has_attribute(node, "onclick")
        || controller_node_has_authored_media(node)) return false;
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    if (runtime != NULL
        && (controller->navigation->page.script_result.event_handlers_invoked
                != handlers_before
            || script_runtime_has_pending_navigation(runtime)
            || script_runtime_has_pending_media_request(runtime)
            || controller->navigation->page.script_result
                   .form_submission_requested)) return false;
    char label[192];
    const char *association = NULL;
    if (!controller_activation_label(
            node, label, sizeof(label), &association)) return false;
    return controller_build_structured_audio_action(
        controller, node, association, action);
}

/* The form's default button is its first submit button in tree order,
   disabled or not: a disabled one means Enter submits nothing (HTML
   implicit submission; Chrome's HTMLFormElement::SubmitImplicitly). */
static bool form_implicit_controls(lxb_dom_node_t *form, bool native_basic,
                                   lxb_dom_node_t **default_submitter,
                                   size_t *blocking_fields)
{
    lxb_dom_node_t *root = form_tree_root(form);
    if (root == NULL) return false;
    size_t id_length = 0;
    const char *id = form_explicit_owner_id(form, root, &id_length);
    if (native_basic) root = form;
    size_t visited = 0;
    for (lxb_dom_node_t *at = root->first_child; at != NULL;
         at = form_tree_next(at, root, false)) {
        if (visited++ == CONTROLLER_FORM_NODE_LIMIT) return false;
        if (*default_submitter == NULL && node_is_submit_button(at)
            && form_control_has_owner(at, form, id, id_length)) {
            *default_submitter = at;
        }
        if (input_blocks_implicit_submission(at)
            && form_control_has_owner(at, form, id, id_length)
            && !node_effectively_disabled(at)) (*blocking_fields)++;
    }
    return true;
}

static bool controller_build_form_action_with_outcome(
    BrowserController *controller, lxb_dom_node_t *form,
    lxb_dom_node_t *submitter, bool dispatch_submit_event,
    ControllerActivationOutcome initial_outcome, ControllerAction *action);

static bool controller_build_implicit_form_action(
    BrowserController *controller, lxb_dom_node_t *input,
    ControllerActivationOutcome initial_outcome, ControllerAction *action)
{
    lxb_dom_node_t *form = form_owner(input);
    if (form == NULL || node_effectively_disabled(input)
        || !input_blocks_implicit_submission(input)) return false;
    lxb_dom_node_t *submitter = NULL;
    size_t blocking_fields = 0;
    if (!form_implicit_controls(form,
            controller_node_in_native_basic_root(controller, form),
            &submitter, &blocking_fields))
        return false;
    if (submitter != NULL && node_effectively_disabled(submitter))
        return false;
    if (submitter != NULL) {
        long form_handle = controller_node_snapshot_handle(controller, form);
        long submitter_handle = controller_node_snapshot_handle(
            controller, submitter);
        if (controller->navigation->page.runtime != NULL
            && (form_handle == 0 || submitter_handle == 0)) return false;
        ControllerActivationOutcome submitter_outcome =
            controller_dispatch_activation(controller, submitter, false);
        if (submitter_outcome == CONTROLLER_ACTIVATION_CANCELLED
            || submitter_outcome == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
            memset(action, 0, sizeof(*action));
            action->activation_outcome = submitter_outcome;
            return true;
        }
        form = controller_node_snapshot_resolve(
            controller, form_handle, form);
        submitter = controller_node_snapshot_resolve(
            controller, submitter_handle, submitter);
        if (form == NULL || submitter == NULL
            || form_owner(submitter) != form) {
            memset(action, 0, sizeof(*action));
            action->activation_outcome = submitter_outcome;
            return true;
        }
        return controller_build_form_action_with_outcome(
            controller, form, submitter, true,
            submitter_outcome == CONTROLLER_ACTIVATION_NOT_DISPATCHED
                ? initial_outcome : submitter_outcome,
            action);
    }
    if (blocking_fields > 1) return false;
    return controller_build_form_action_with_outcome(
        controller, form, NULL, true, initial_outcome, action);
}

static bool controller_close_native_dialog(BrowserController *controller,
                                           lxb_dom_node_t *form);

static bool controller_prepare_form_action(
    BrowserController *controller, lxb_dom_node_t *form,
    lxb_dom_node_t *submitter, bool dispatch_submit_event,
    ControllerActivationOutcome initial_outcome, ControllerAction *action)
{
    if (controller == NULL || controller->navigation == NULL
        || form == NULL || action == NULL || !document_element_name_is(form, "form")
        || (submitter != NULL && form_owner(submitter) != form)) {
        return false;
    }
    NavigationSession *navigation = controller->navigation;
    bool native_basic_form = controller_node_in_native_basic_root(
        controller, form);
    ScriptRuntime *callback_runtime = dispatch_submit_event
        && navigation->page.runtime != NULL && !native_basic_form
        ? navigation->page.runtime : NULL;
    long form_handle = callback_runtime == NULL ? 0
        : controller_node_snapshot_handle(controller, form);
    long submitter_handle = callback_runtime == NULL || submitter == NULL ? 0
        : controller_node_snapshot_handle(controller, submitter);
    if (callback_runtime != NULL
        && (form_handle == 0 || (submitter != NULL && submitter_handle == 0))) {
        return false;
    }
    memset(action, 0, sizeof(*action));
    action->activation_outcome = initial_outcome;
    action->navigation_source = dispatch_submit_event
        ? CONTROLLER_NAVIGATION_USER : CONTROLLER_NAVIGATION_SCRIPT;
    if (dispatch_submit_event
        && (navigation->page.runtime == NULL || native_basic_form)
        && action->activation_outcome
               == CONTROLLER_ACTIVATION_NOT_DISPATCHED) {
        action->activation_outcome = CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE;
    }
    bool native_body_ready = false;
    if (callback_runtime != NULL) {
        script_runtime_clear_form_submission_body(callback_runtime, true);
        bool dispatched = navigation_dispatch_node_submit_event(
            navigation, form, submitter);
        native_body_ready = dispatched;
        form = controller_node_snapshot_resolve(
            controller, form_handle, form);
        if (submitter != NULL) {
            submitter = controller_node_snapshot_resolve(
                controller, submitter_handle, submitter);
        }
        if (dispatched
            && navigation->page.script_result.last_event_cancelled) {
            action->activation_outcome = CONTROLLER_ACTIVATION_CANCELLED;
            return true;
        }
        if (dispatched
            && action->activation_outcome
                   == CONTROLLER_ACTIVATION_NOT_DISPATCHED) {
            action->activation_outcome = CONTROLLER_ACTIVATION_DELIVERED;
        }
        if (!dispatched) {
            action->activation_outcome =
                !navigation->page.script_result.event_dispatch_entered
                    ? CONTROLLER_ACTIVATION_RUNTIME_REFUSED
                    : CONTROLLER_ACTIVATION_RUNTIME_FAILED;
            if (form == NULL) return true;
            /* A handler can call preventDefault() and then exhaust its task
               budget before dispatch returns the cancellation bit. Form
               submission can carry credentials and side effects, so this
               uncertain partial delivery is deliberately fail-closed. */
            if (action->activation_outcome
                    == CONTROLLER_ACTIVATION_RUNTIME_FAILED) return true;
        }
        if (form == NULL || !document_element_name_is(form, "form")) return true;
        if (submitter != NULL && form_owner(submitter) != form)
            submitter = NULL;
    }
    /* Basic admission accepts only safe GET/search controls. Recheck that
       property at the native submission sink so a lingering author realm
       cannot turn the projected form into POST between extraction and use. */
    if (native_basic_form && !controller_form_method_is_get(form)) {
        action->type = CONTROLLER_ACTION_NONE;
        return true;
    }
    lxb_dom_node_t *override = native_basic_form ? NULL : submitter;
    lxb_dom_node_t *method_node = override != NULL
        && has_attribute(override, "formmethod") ? override : form;
    const char *method_attribute = method_node == override ? "formmethod" : "method";
    if (attribute_is(method_node, method_attribute, "dialog")) {
        /* A live realm handles the default (including returnValue) itself.
           Without a realm, closing a dialog is still a native HTML action. */
        return navigation->page.runtime != NULL
            || controller_close_native_dialog(controller, form);
    }
    const NavigationEntry *current = navigation_current(navigation);
    if (current == NULL) return false;
    /* A submit button overrides the form's action and method, except on a
       projected Basic form, whose admission rests on the form's own GET. */
    size_t action_length = 0;
    const char *target = override == NULL ? NULL
        : document_attribute(override, "formaction", &action_length);
    if (target == NULL)
        target = document_attribute(form, "action", &action_length);
    char target_copy[NAVIGATION_URL_LIMIT];
    const char *resolution_base = current->url;
    if (target == NULL || action_length == 0) {
        snprintf(target_copy, sizeof(target_copy), "%s", current->url);
    } else {
        if (action_length >= sizeof(target_copy)) return false;
        memcpy(target_copy, target, action_length);
        target_copy[action_length] = '\0';
        /* An authored relative action resolves against the document's
           computed base URL. Empty action remains the current document URL,
           as required by HTML form submission. */
        if (navigation->page.resource_base_url[0] != '\0') {
            resolution_base = navigation->page.resource_base_url;
        }
    }
    if (!fetch_resolve_url(resolution_base, target_copy, action->url,
                           sizeof(action->url))) return false;
    if (!tilefinch_csp_allows_form_action(
            &navigation->page.document.content_security_policy,
            action->url)) return false;
    bool post = attribute_is(method_node, method_attribute, "post");
    lxb_dom_node_t *type_node = override != NULL
        && has_attribute(override, "formenctype") ? override : form;
    const char *type_attribute = type_node == override ? "formenctype" : "enctype";
    bool plain_text = post && attribute_is(type_node, type_attribute, "text/plain");
    bool multipart = post && attribute_is(type_node, type_attribute,
                                          "multipart/form-data");
    char boundary[CONTROLLER_FORM_BOUNDARY_LENGTH + 1u] = {0};
    snprintf(action->method, sizeof(action->method), "%s",
             post ? "POST" : "GET");
    snprintf(action->content_type, sizeof(action->content_type), "%s",
             plain_text ? "text/plain" : "application/x-www-form-urlencoded");
    action->type = CONTROLLER_ACTION_FORM_SUBMIT;
    /* With a live realm the entry list comes from script: it holds control
       values native state cannot (above DOCUMENT_CONTROL_VALUE_LIMIT) and
       what `formdata` listeners added. A list which failed to build is
       refused, not replaced by those stale values. */
    char *entries = NULL;
    size_t entries_length = 0;
    ScriptFormBodyTake take = navigation->page.runtime != NULL
            && !native_basic_form
            && (!dispatch_submit_event || native_body_ready)
        ? script_runtime_take_form_submission_body(
              navigation->page.runtime, dispatch_submit_event, navigation->budget,
              NAVIGATION_FORM_BODY_LIMIT, &entries, &entries_length)
        : SCRIPT_FORM_BODY_NONE;
    if (take == SCRIPT_FORM_BODY_REFUSED
        || (take == SCRIPT_FORM_BODY_TAKEN && multipart)
        || (take == SCRIPT_FORM_BODY_BINARY && !multipart)) {
        budget_free(navigation->budget, entries);
        action->type = CONTROLLER_ACTION_NONE;
        return false;
    }
    if (multipart) {
        if (take == SCRIPT_FORM_BODY_BINARY) {
            /* Read the encoder's boundary from the opening delimiter,
               leaving the binary payload untouched. */
            const size_t end = 2u + CONTROLLER_FORM_BOUNDARY_LENGTH;
            if (entries_length < end + 2u || memcmp(entries, "--", 2u) != 0
                || strspn(entries + 2u, "0123456789abcdef")
                    != CONTROLLER_FORM_BOUNDARY_LENGTH
                || (memcmp(entries + end, "\r\n", 2u) != 0
                    && (entries_length != end + 4u
                        || memcmp(entries + end, "--\r\n", 4u) != 0))) {
                budget_free(navigation->budget, entries);
                return false;
            }
            memcpy(boundary, entries + 2u, CONTROLLER_FORM_BOUNDARY_LENGTH);
        } else {
            unsigned char random[CONTROLLER_FORM_BOUNDARY_LENGTH / 2u];
            static const char hex[] = "0123456789abcdef";
            if (!tilefinch_platform_secure_random(random, sizeof(random)))
                return false;
            for (size_t i = 0; i < sizeof(random); i++) {
                boundary[2u * i] = hex[random[i] >> 4u];
                boundary[2u * i + 1u] = hex[random[i] & 15u];
            }
        }
        snprintf(action->content_type, sizeof(action->content_type),
                 "multipart/form-data; boundary=%s", boundary);
    }
    if (take == SCRIPT_FORM_BODY_TAKEN || take == SCRIPT_FORM_BODY_BINARY) {
        if (entries_length < sizeof(action->body)) {
            memcpy(action->body, entries, entries_length + 1u);
            action->body_length = entries_length;
            budget_free(navigation->budget, entries);
        } else {
            controller_action_adopt_body(
                navigation, action, entries, entries_length);
        }
    } else if (!controller_serialize_form_body(
                   navigation, form, submitter, action, native_basic_form, plain_text,
                   multipart ? boundary : NULL)) {
        action->type = CONTROLLER_ACTION_NONE;
        return false;
    }
    if (!post) {
        size_t url_length = strlen(action->url);
        char *fragment = strchr(action->url, '#');
        size_t old_end = fragment == NULL
            ? url_length : (size_t) (fragment - action->url);
        const char *query = memchr(action->url, '?', old_end);
        size_t insert_at = query == NULL
            ? old_end : (size_t) (query - action->url);
        size_t suffix = url_length - old_end;
        bool fits = action->body_length < sizeof(action->url) - insert_at - suffix - 1u;
        if (fits) {
            size_t needed = action->body_length + 1u;
            memmove(action->url + insert_at + needed, action->url + old_end,
                    suffix + 1u);
            action->url[insert_at] = '?';
            memcpy(action->url + insert_at + 1u, controller_action_body(action),
                   action->body_length);
        }
        if (action->external_body != NULL) {
            budget_free(navigation->budget, navigation->form_submission_body);
            navigation->form_submission_body = NULL;
        }
        controller_action_clear_body(action);
        if (!fits) return false;
    }
    return true;
}

static bool controller_build_form_action_with_outcome(
    BrowserController *controller, lxb_dom_node_t *form,
    lxb_dom_node_t *submitter, bool dispatch_submit_event,
    ControllerActivationOutcome initial_outcome, ControllerAction *action)
{
    bool prepared = controller_prepare_form_action(
            controller, form, submitter, dispatch_submit_event,
            initial_outcome, action);
    /* A rejected native activation and a queued script request own
       different snapshots. Discard only the one we just handled. */
    if (controller != NULL && controller->navigation != NULL)
        script_runtime_clear_form_submission_body(
            controller->navigation->page.runtime, dispatch_submit_event);
    if (prepared) return true;
    if (action != NULL) {
        memset(action, 0, sizeof(*action));
        action->activation_outcome = initial_outcome;
        action->form_not_sent = true;
    }
    return false;
}

bool controller_build_form_action(
    BrowserController *controller, lxb_dom_node_t *form,
    lxb_dom_node_t *submitter, bool dispatch_submit_event,
    ControllerAction *action)
{
    return controller_build_form_action_with_outcome(
        controller, form, submitter, dispatch_submit_event,
        CONTROLLER_ACTIVATION_NOT_DISPATCHED, action);
}

static lxb_dom_node_t *retained_focus_node(
    const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return NULL;
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    if (runtime != NULL && controller->focus_handle != 0) {
        return script_runtime_node_handle_resolve(
            runtime, controller->focus_handle);
    }
    return controller->focus_node;
}

static void retain_focus_node(BrowserController *controller,
                              lxb_dom_node_t *node)
{
    if (retained_focus_node(controller) != node
        && ++controller->focus_serial == 0) ++controller->focus_serial;
    controller->focus_node = node;
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    controller->focus_handle = runtime == NULL || node == NULL
        ? 0 : script_runtime_node_weak_handle(runtime, node);
}

static lxb_dom_node_t *retained_pointer_down_node(
    const BrowserController *controller)
{
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    if (runtime != NULL) {
        return controller->pointer_down_handle == 0 ? NULL
            : script_runtime_node_handle_resolve(
                  runtime, controller->pointer_down_handle);
    }
    return controller->pointer_down_node;
}

static void retain_pointer_down_node(BrowserController *controller,
                                     lxb_dom_node_t *node)
{
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    controller->pointer_down_node = runtime == NULL ? node : NULL;
    controller->pointer_down_handle = runtime == NULL || node == NULL
        ? 0 : script_runtime_node_weak_handle(runtime, node);
    controller->pointer_down_active = node != NULL
        && (runtime == NULL || controller->pointer_down_handle != 0);
}

static lxb_dom_node_t *retained_pointer_hover_node(
    const BrowserController *controller)
{
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    if (runtime != NULL) {
        return controller->pointer_hover_handle == 0 ? NULL
            : script_runtime_node_handle_resolve(
                  runtime, controller->pointer_hover_handle);
    }
    return controller->pointer_hover_node;
}

static void retain_pointer_hover_node(BrowserController *controller,
                                      lxb_dom_node_t *node)
{
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    controller->pointer_hover_node = runtime == NULL ? node : NULL;
    controller->pointer_hover_handle = runtime == NULL || node == NULL
        ? 0 : script_runtime_node_weak_handle(runtime, node);
}

static void clear_link_focus_identity(BrowserController *controller)
{
    controller->focus_link_url[0] = '\0';
    controller->focus_link_url_length = 0;
}

static bool link_region_matches_focus(const BrowserController *controller,
                                      const LinkRegion *link)
{
    return controller->focus_link_url_length != 0 && link != NULL
        && link->url_length == controller->focus_link_url_length
        && memcmp(link->url, controller->focus_link_url,
                  link->url_length) == 0;
}

static bool retain_link_focus(BrowserController *controller, size_t index);

static bool resolve_link_focus_by_url(BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL
        || controller->focus_kind != CONTROLLER_FOCUS_LINK
        || controller->focus_link_url_length == 0) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    if (controller->focus_index < layout->link_count
        && link_region_matches_focus(
            controller, &layout->links[controller->focus_index])) {
        return retain_link_focus(controller, controller->focus_index);
    }
    for (size_t i = 0; i < layout->link_count; i++) {
        if (link_region_matches_focus(controller, &layout->links[i])) {
            return retain_link_focus(controller, i);
        }
    }
    return false;
}

static bool retain_link_focus(BrowserController *controller, size_t index)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    if (index >= layout->link_count) return false;
    const LinkRegion *link = &layout->links[index];
    if (link->url_length == 0) return false;
    controller->focus_kind = CONTROLLER_FOCUS_LINK;
    controller->focus_index = index;
    /* A URL too long for the identity buffer keeps focus on the node alone.
       Refusing focus here stopped linear traversal dead at such a link;
       controller_activate refuses to follow it instead. */
    if (link->url_length >= sizeof(controller->focus_link_url)) {
        clear_link_focus_identity(controller);
        if (link->node == NULL) return false;
    } else {
        memcpy(controller->focus_link_url, link->url, link->url_length);
        controller->focus_link_url[link->url_length] = '\0';
        controller->focus_link_url_length = link->url_length;
    }
    retain_focus_node(controller, link->node);
    return true;
}

static bool resolve_focus_node(BrowserController *controller,
                               lxb_dom_node_t *node)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    /* A live retained node is stronger than a URL shared by several links. */
    if (node == NULL && controller->focus_kind == CONTROLLER_FOCUS_LINK
        && resolve_link_focus_by_url(controller)) return true;
    if (controller->focus_kind == CONTROLLER_FOCUS_POINTER
        && controller->pointer_node == node) return true;
    if (controller->focus_kind == CONTROLLER_FOCUS_LINK
        && controller->focus_index < layout->link_count
        && layout->links[controller->focus_index].node == node) {
        retain_focus_node(controller, node);
        return true;
    }
    if (controller->focus_kind == CONTROLLER_FOCUS_CONTROL
        && controller->focus_index < layout->control_count
        && layout->controls[controller->focus_index].node == node) {
        retain_focus_node(controller, node);
        return true;
    }
    bool control = false;
    size_t index = 0;
    if (layout_focus_for_node(layout, node, &control, &index)) {
        controller->focus_kind = control ? CONTROLLER_FOCUS_CONTROL
                                         : CONTROLLER_FOCUS_LINK;
        controller->focus_index = index;
        if (control) {
            clear_link_focus_identity(controller);
            retain_focus_node(controller, node);
        } else if (!retain_link_focus(controller, index)) {
            return false;
        }
        return true;
    }
    /* OOM while constructing the optional index must not change focus
       correctness. Only that case retains the former bounded linear path. */
    if (layout->focus_index == NULL) {
        for (size_t i = 0; i < layout->link_count; i++) {
            if (layout->links[i].node != node) continue;
            controller->focus_kind = CONTROLLER_FOCUS_LINK;
            controller->focus_index = i;
            return retain_link_focus(controller, i);
        }
        for (size_t i = 0; i < layout->control_count; i++) {
            if (layout->controls[i].node != node) continue;
            controller->focus_kind = CONTROLLER_FOCUS_CONTROL;
            controller->focus_index = i;
            clear_link_focus_identity(controller);
            retain_focus_node(controller, node);
            return true;
        }
    }
    /* A relayout may replace the region owner while preserving the authored
       link and URL. Try that semantic identity even when the old weak node is
       still live; requiring node == NULL made the stale-but-live case eat the
       next activation. Never clear identity on failure: callers need it for
       same-press recovery and a later layout may represent it again. */
    if (resolve_link_focus_by_url(controller)) return true;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-focus-resolve: result=unresolved kind=%d index=%zu "
           "node=%s url=%s links=%zu controls=%zu hash=%s\n",
           (int) controller->focus_kind, controller->focus_index,
           node == NULL ? "missing" : "live",
           controller->focus_link_url_length == 0 ? "missing" : "present",
           layout->link_count, layout->control_count,
           layout->focus_index == NULL ? "absent" : "miss");
#endif
    return false;
}

static bool current_focus_region(const BrowserController *controller,
                                 bool *control, size_t *index)
{
    if (controller == NULL || controller->navigation == NULL
        || control == NULL || index == NULL) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    lxb_dom_node_t *focus_node = retained_focus_node(controller);
    bool want_control =
        controller->focus_kind == CONTROLLER_FOCUS_CONTROL;
    if (controller->focus_kind != CONTROLLER_FOCUS_LINK && !want_control) {
        return false;
    }
    if (focus_node == NULL
        && (want_control || controller->focus_link_url_length == 0)) {
        return false;
    }
    size_t candidate = controller->focus_index;
    if (!want_control && focus_node == NULL
        && controller->focus_link_url_length != 0) {
        if (candidate < layout->link_count
            && link_region_matches_focus(controller, &layout->links[candidate])) {
            *control = false;
            *index = candidate;
            return true;
        }
        for (size_t i = 0; i < layout->link_count; i++) {
            if (!link_region_matches_focus(controller, &layout->links[i])) {
                continue;
            }
            *control = false;
            *index = i;
            return true;
        }
        return false;
    }
    if ((!want_control && candidate < layout->link_count
         && layout->links[candidate].node == focus_node)
        || (want_control && candidate < layout->control_count
            && layout->controls[candidate].node == focus_node)) {
        *control = want_control;
        *index = candidate;
        return true;
    }
    if (layout_focus_for_node(
            layout, focus_node, control, index)) return true;
    if (layout->focus_index == NULL) {
        for (size_t i = 0; i < layout->link_count; i++) {
            if (layout->links[i].node != focus_node) continue;
            *control = false;
            *index = i;
            return true;
        }
        for (size_t i = 0; i < layout->control_count; i++) {
            if (layout->controls[i].node != focus_node) continue;
            *control = true;
            *index = i;
            return true;
        }
    }
    if (!want_control && controller->focus_link_url_length != 0) {
        if (candidate < layout->link_count
            && link_region_matches_focus(
                controller, &layout->links[candidate])) {
            *control = false;
            *index = candidate;
            return true;
        }
        for (size_t i = 0; i < layout->link_count; i++) {
            if (!link_region_matches_focus(controller, &layout->links[i])) {
                continue;
            }
            *control = false;
            *index = i;
            return true;
        }
    }
    return false;
}

static void controller_refresh_authored_focus_outline_impl(
    BrowserController *controller, lxb_dom_node_t *node)
{
    if (controller == NULL || controller->navigation == NULL) return;
    controller->has_authored_focus_outline = false;
    controller->authored_focus_stylesheet_generation =
        controller->navigation->page.stylesheet.build_generation;
    controller->authored_focus_relayout_generation =
        controller->navigation->incremental_relayouts;
    if (node == NULL
        || (controller->focus_kind != CONTROLLER_FOCUS_LINK
            && controller->focus_kind != CONTROLLER_FOCUS_CONTROL)) return;
    if (controller->navigation->focus_outline_cache_valid
        && controller->navigation->focus_outline_cache_node == node
        && controller->navigation->focus_outline_cache_stylesheet_generation
               == controller->navigation->page.stylesheet.build_generation
        && controller->navigation->focus_outline_cache_relayout_generation
               == controller->navigation->incremental_relayouts) {
        controller->authored_focus_outline = (ControllerFocusOutline) {
            .color = controller->navigation->focus_outline_cache_color,
            .offset = controller->navigation->focus_outline_cache_offset,
            .alpha = controller->navigation->focus_outline_cache_alpha,
            .width = controller->navigation->focus_outline_cache_width,
            .style = controller->navigation->focus_outline_cache_style
        };
        controller->has_authored_focus_outline =
            controller->authored_focus_outline.alpha != 0
            && controller->authored_focus_outline.width != 0
            && controller->authored_focus_outline.style != STYLE_OUTLINE_NONE;
        controller->navigation->focus_outline_cache_valid = false;
        controller->navigation->focus_outline_cache_node = NULL;
        return;
    }
    lxb_dom_node_t *ancestors[64];
    size_t count = 0;
    for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (count == sizeof(ancestors) / sizeof(ancestors[0])) return;
        ancestors[count++] = at;
    }
    /* Match layout's inheritance seed and canonical ancestor styles. Rewalking
       body :has() selectors on every d-pad press can dominate input dispatch.
       The existing cache owns mutation/font/stylesheet invalidation; never
       retain a second controller-side DOM/style cache. The focused node itself
       is still resolved afresh below on both sides of its temporary marker. */
    ComputedStyle parent = layout_initial_root_style();
    const Stylesheet *sheet = &controller->navigation->page.stylesheet;
    while (count != 0) {
        ComputedStyle next;
        (void) layout_reuse_cache_resolve_style(
            controller->navigation->page.layout_reuse, sheet,
            controller->navigation->fonts, ancestors[--count], &parent, &next);
        parent = next;
    }
    ComputedStyle normal = {0}, focused = {0};
    if (!style_focus_change_is_outline_only(
            &controller->navigation->page.stylesheet, node,
            &parent, &normal, &focused)) return;
    unsigned width = computed_style_outline_width(&focused);
    unsigned line_style = computed_style_outline_style(&focused);
    if (width == 0 || width > UINT8_MAX
        || line_style == STYLE_OUTLINE_NONE
        || line_style > UINT8_MAX) return;
    bool current_color =
        (focused.outline_state & STYLE_OUTLINE_CURRENT_COLOR) != 0;
    controller->authored_focus_outline = (ControllerFocusOutline) {
        .color = current_color ? focused.color : focused.outline_color,
        .offset = computed_style_outline_offset(&focused),
        .alpha = current_color ? focused.color_alpha : focused.outline_alpha,
        .width = (uint8_t) width,
        .style = (uint8_t) line_style
    };
    controller->has_authored_focus_outline =
        controller->authored_focus_outline.alpha != 0;
}

static void controller_refresh_authored_focus_outline(
    BrowserController *controller, lxb_dom_node_t *node)
{
#ifndef TILEFINCH_NO_TRACE
    uint64_t started = tilefinch_platform_monotonic_time_us();
#endif
    controller_refresh_authored_focus_outline_impl(controller, node);
#ifndef TILEFINCH_NO_TRACE
    uint64_t finished = tilefinch_platform_monotonic_time_us();
    if (controller != NULL && finished >= started) {
        uint64_t elapsed = finished - started;
        controller->focus_outline_us = elapsed > UINT64_MAX - controller->focus_outline_us
            ? UINT64_MAX : controller->focus_outline_us + elapsed;
    }
#endif
}

static bool synchronize_dom_focus(BrowserController *controller,
                                  lxb_dom_node_t *node)
{
    NavigationSession *navigation = controller->navigation;
    /* The selected region still belongs to the committed layout here. Give
       the frontend a chance to show its native focus indicator before author
       focus handlers or focus styling mutate that borrowed DOM. Do not move
       scroll or dispatch events reentrantly at this presentation boundary. */
    controller->has_authored_focus_outline = false;
    if (!tilefinch_platform_cooperate_at(
            "page-focus-feedback", 1, TILEFINCH_COOPERATE_FOCUS_FEEDBACK)) return false;
    if (navigation->page.runtime != NULL) {
        /*
         * Focus movement is a user-agent operation. A page-realm failure
         * must not swallow the d-pad press; focus events are notifications,
         * and `focus` is not cancelable.
         */
        (void) navigation_dispatch_node_event(navigation, node, "focus");
    }
    bool resolved = resolve_focus_node(controller, node);
    if (!resolved) {
        controller->has_authored_focus_outline = false;
        return false;
    }
    controller_refresh_authored_focus_outline(controller, node);
    return true;
}

static bool select_flat_focus(BrowserController *controller, size_t flat)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    lxb_dom_node_t *node = NULL;
    if (flat < layout->link_count) {
        if (!retain_link_focus(controller, flat)) return false;
        node = layout->links[flat].node;
    } else {
        controller->focus_kind = CONTROLLER_FOCUS_CONTROL;
        controller->focus_index = flat - layout->link_count;
        clear_link_focus_identity(controller);
        node = layout->controls[controller->focus_index].node;
        retain_focus_node(controller, node);
    }
    controller->focus_moves++;
    return synchronize_dom_focus(controller, node)
           && controller_reveal_focus(controller);
}

static size_t flat_focus(const BrowserController *controller)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    return controller->focus_kind == CONTROLLER_FOCUS_CONTROL
           ? layout->link_count + controller->focus_index
           : controller->focus_index;
}

static lxb_dom_node_t *flat_focus_node(const LayoutDocument *layout,
                                      size_t flat)
{
    if (layout == NULL) return NULL;
    if (flat < layout->link_count) return layout->links[flat].node;
    flat -= layout->link_count;
    return flat < layout->control_count ? layout->controls[flat].node : NULL;
}

static bool focus_region_rect(const BrowserController *controller,
                              const LayoutScrollPlacementIndex *scrolls,
                              bool control, size_t index,
                              bool require_area,
                              int *x, int *y, int *width, int *height);

/* The engine's declared media card, when it is laid out on the current
   screen: the first forward stop from no focus. Sequential order puts
   links before controls, so without this the first d-pad press lands on
   link 0 and the card (a control at body top) needs a second, spatial
   move. Off-screen cards keep ordinary order so the press never scrolls
   the reader away. */
static bool controller_visible_media_card(
    const BrowserController *controller, size_t *flat)
{
    const PocDocument *document = &controller->navigation->page.document;
    if (document->declared_video_card_node == NULL
        && document->reader_declared_video_card_node == NULL) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    const NavigationEntry *entry = navigation_current(controller->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    for (size_t index = 0; index < layout->control_count; index++) {
        if (!controller_is_declared_media_card(
                controller, layout->controls[index].node)) continue;
        int x = 0, y = 0, width = 0, height = 0;
        if (focus_region_rect(controller, NULL, true, index, true,
                              &x, &y, &width, &height)
            && y < scroll_y + controller->viewport_height
            && y + height > scroll_y) {
            *flat = layout->link_count + index;
            return true;
        }
    }
    return false;
}

typedef struct {
    size_t flat;
    int x, y, height;
} BasicFocusStop;

static bool basic_focus_precedes(const BasicFocusStop *a, const BasicFocusStop *b)
{
    if (a->y != b->y) return a->y < b->y;
    if (a->x != b->x) return a->x < b->x;
    return a->flat < b->flat;
}

/* The simplified layout has no authored tab order. Interleave links and
   controls by their displayed position instead of sending the reader
   through every link before a visible search field or disclosure. No
   second index or sorting allocation: scan the admitted regions once. */
static bool controller_basic_focus_relative(BrowserController *controller,
                                            bool forward)
{
    NavigationSession *nav = controller->navigation;
    const LayoutDocument *layout = &nav->page.layout;
    const NavigationEntry *entry = navigation_current(nav);
    int top = entry == NULL ? 0 : entry->scroll_y;
    int64_t bottom = (int64_t) top + controller->viewport_height;
    bool adjusted = layout->fixed_count != 0 || layout->sticky_count != 0
        || layout->scroll_container_count != 0;
    lxb_dom_node_t *current = retained_focus_node(controller);
    BasicFocusStop origin = {0};
    bool have_origin = false;
    if (current != NULL && resolve_focus_node(controller, current)) {
        bool control = controller->focus_kind == CONTROLLER_FOCUS_CONTROL;
        origin.flat = flat_focus(controller);
        have_origin = focus_region_rect(controller, NULL, control,
            controller->focus_index, true, &origin.x, &origin.y, NULL,
            &origin.height) && origin.y < bottom
            && (int64_t) origin.y + origin.height > top;
    }
    BasicFocusStop best = {.flat = SIZE_MAX};
    unsigned best_band = 3u;
    size_t count = layout->link_count + layout->control_count;
    for (size_t flat = 0; flat < count; flat++) {
        bool control = flat >= layout->link_count;
        size_t index = control ? flat - layout->link_count : flat;
        lxb_dom_node_t *node = flat_focus_node(layout, flat);
        if (node == NULL || node == current) continue;
        BasicFocusStop stop = {.flat = flat};
        int width;
        if (adjusted) {
            if (!focus_region_rect(controller, NULL, control, index, true,
                    &stop.x, &stop.y, &width, &stop.height)) continue;
        } else if (control) {
            const ControlRegion *r = &layout->controls[index];
            stop.x = r->x; stop.y = r->y; stop.height = r->height; width = r->width;
        } else {
            const LinkRegion *r = &layout->links[index];
            stop.x = r->x; stop.y = r->y; stop.height = r->height; width = r->width;
        }
        if (width <= 0 || stop.height <= 0) continue;
        if (have_origin
            && !(forward ? basic_focus_precedes(&origin, &stop)
                         : basic_focus_precedes(&stop, &origin))) continue;
        bool above = (int64_t) stop.y + stop.height <= top;
        bool below = stop.y >= bottom;
        unsigned band = have_origin || (!above && !below) ? 0u
            : (forward ? below : above) ? 1u : 2u;
        if (band > best_band) continue;
        bool first = forward != (band == 2u);
        if (band == best_band
            && !(first ? basic_focus_precedes(&stop, &best)
                       : basic_focus_precedes(&best, &stop))) continue;
        if (!control && index != 0u && layout->links[index - 1u].node == node
            && layout->links[index - 1u].width > 0
            && layout->links[index - 1u].height > 0) continue;
        bool indexed_control = false;
        size_t indexed = 0;
        if (!control && layout_focus_for_node(layout, node, &indexed_control, &indexed)
            && !indexed_control && indexed != index
            && layout->links[indexed].width > 0 && layout->links[indexed].height > 0)
            continue;
        best = stop;
        best_band = band;
    }
    if (best.flat != SIZE_MAX) return select_flat_focus(controller, best.flat);
    /* Do not wrap to the top of a long reading view. Request the rest of
       a provisional layout only when the built prefix ran out of stops. */
    return current != NULL && !nav->page.layout_provisional;
}

#ifdef TILEFINCH_LIBRARY_BRIDGE
static lxb_dom_node_t *dial_group(lxb_dom_node_t *node)
{
    for (unsigned depth = 0; node && depth < 512; ++depth, node = node->parent)
        if (has_attribute(node, "data-tf-group")) return node;
    return NULL;
}
#endif

static bool controller_focus_relative(BrowserController *controller,
                                      bool forward, int dial)
{
    size_t count = focus_count(controller);
    if (count == 0) return false;
    bool had_focus = controller->focus_kind == CONTROLLER_FOCUS_LINK
        || controller->focus_kind == CONTROLLER_FOCUS_CONTROL;
    size_t card = 0u;
    if (!dial && !had_focus && forward
        && controller_visible_media_card(controller, &card))
        return select_flat_focus(controller, card);
    if (controller->navigation->page.basic_presentation)
        return controller_basic_focus_relative(controller, forward);
    bool resolved = !had_focus || resolve_focus_node(
        controller, retained_focus_node(controller));
    lxb_dom_node_t *current = had_focus
        ? retained_focus_node(controller) : NULL;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    lxb_dom_node_t *group = dial && resolved ? dial_group(current) : NULL;
#endif
    size_t candidate = forward ? count - 1u : 0u;
    if (had_focus) {
        const LayoutDocument *layout = &controller->navigation->page.layout;
        if (resolved) {
            candidate = flat_focus(controller);
        } else if (controller->focus_kind == CONTROLLER_FOCUS_LINK
                   && layout->link_count != 0) {
            candidate = controller->focus_index < layout->link_count
                ? controller->focus_index : layout->link_count - 1u;
        } else if (controller->focus_kind == CONTROLLER_FOCUS_CONTROL
                   && layout->control_count != 0) {
            size_t control = controller->focus_index < layout->control_count
                ? controller->focus_index : layout->control_count - 1u;
            candidate = layout->link_count + control;
        }
    }
    /*
     * LinkRegion is a hit-test fragment, not a tab stop. A wrapped anchor may
     * contribute many adjacent regions; walk at most the raw region count and
     * select the next distinct DOM node without allocating a second focus map.
     */
    for (size_t visited = 0; visited < count; visited++) {
        candidate = forward
            ? (candidate + 1u == count ? 0u : candidate + 1u)
            : (candidate == 0 ? count - 1u : candidate - 1u);
        const LayoutDocument *layout = &controller->navigation->page.layout;
        /* Hidden regions retain identity for later CSS/DOM updates, but are
           not usable tab stops. Match the directional path's area admission;
           do not reject ordinary off-viewport targets, which reveal/scroll.
           A clipped skip link with real geometry can still reveal on focus. */
        if (candidate < layout->link_count) {
            const LinkRegion *region = &layout->links[candidate];
            if (region->width <= 0 || region->height <= 0) continue;
        } else {
            const ControlRegion *region =
                &layout->controls[candidate - layout->link_count];
            if (region->width <= 0 || region->height <= 0) continue;
        }
        lxb_dom_node_t *node = flat_focus_node(
            layout, candidate);
        if (node == NULL || (current != NULL && node == current)) continue;
#ifdef TILEFINCH_LIBRARY_BRIDGE
        if (dial) {
            if (candidate >= layout->link_count && node_effectively_disabled(node)) continue;
            if (current && resolved && (dial_group(node) == group) != (dial == 1)) continue;
        }
#endif
        return select_flat_focus(controller, candidate);
    }
    /* A page with one semantic focus target has nowhere to move. Treat the
       input as handled without dispatching a duplicate focus event. */
    return current != NULL;
}

bool controller_init(BrowserController *controller,
                     NavigationSession *navigation)
{
    if (controller == NULL || navigation == NULL
        || !navigation->page.loaded) return false;
    memset(controller, 0, sizeof(*controller));
    controller->navigation = navigation;
    controller->viewport_height = navigation->viewport.css_height > 0
                                  ? navigation->viewport.css_height
                                  : CONTROLLER_DEFAULT_VIEWPORT_HEIGHT;
    controller->focus_margin = viewport_device_to_css(
        &navigation->viewport, CONTROLLER_DEFAULT_FOCUS_MARGIN);
    if (controller->focus_margin < 1) controller->focus_margin = 1;
    return true;
}

bool controller_configure_viewport(BrowserController *controller,
                                   int viewport_height, int focus_margin)
{
    if (controller == NULL || controller->navigation == NULL
        || viewport_height <= 0 || focus_margin < 0) return false;
    const ViewportContext *viewport = &controller->navigation->viewport;
    int css_height = viewport_device_to_css(viewport, viewport_height);
    int css_margin = viewport_device_to_css(viewport, focus_margin);
    if (css_margin < 1 && focus_margin > 0) css_margin = 1;
    if (css_height <= 0 || css_margin * 2 >= css_height) return false;
    controller->viewport_height = css_height;
    controller->focus_margin = css_margin;
    return true;
}

bool controller_focus_next(BrowserController *controller)
{
    return controller_focus_relative(controller, true, 0);
}

bool controller_focus_previous(BrowserController *controller)
{
    return controller_focus_relative(controller, false, 0);
}

#ifdef TILEFINCH_LIBRARY_BRIDGE
bool controller_focus_dial(BrowserController *controller, bool forward, bool groups)
{
    return controller_focus_relative(controller, forward, groups ? 2 : 1);
}
#endif

/* A link or control region where the reader sees it: moved by the scroll
   containers around it (as paint moves it) and, for viewport-fixed
   content, pinned to the viewport at the current document scroll. The
   result is in document coordinates. `scrolls` may be NULL, or prepared
   once for a pass over many regions. */
static bool focus_region_rect(const BrowserController *controller,
                              const LayoutScrollPlacementIndex *scrolls,
                              bool control, size_t index,
                              bool require_area,
                              int *x, int *y, int *width, int *height)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    int rx, ry, rw, rh;
    lxb_dom_node_t *node;
    if (control) {
        if (index >= layout->control_count) return false;
        const ControlRegion *region = &layout->controls[index];
        rx = region->x; ry = region->y;
        rw = region->width; rh = region->height;
        node = region->node;
    } else {
        if (index >= layout->link_count) return false;
        const LinkRegion *region = &layout->links[index];
        rx = region->x; ry = region->y;
        rw = region->width; rh = region->height;
        node = region->node;
    }
    if (require_area && (rw <= 0 || rh <= 0)) return false;
    LayoutScrollPlacement placement;
    if (layout_node_scroll_placement(layout, scrolls, node, &placement)) {
        rx = controller_add_coordinate(rx, placement.dx);
        ry = controller_add_coordinate(ry, placement.dy);
    }
    const NavigationEntry *entry =
        navigation_current(controller->navigation);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    int fixed_dy = 0;
    if (fixed_region_offset(layout, control, index,
                            controller->viewport_height, scroll_y,
                            &fixed_dy)) {
        ry += fixed_dy + scroll_y;
    } else if (layout->sticky_count != 0) {
        ry = controller_add_coordinate(ry, layout_node_sticky_offset(
            layout, node, scroll_y, controller->viewport_height));
    }
    if (x != NULL) *x = rx;
    if (y != NULL) *y = ry;
    if (width != NULL) *width = rw;
    if (height != NULL) *height = rh;
    return true;
}

static bool focus_candidate_score(ControllerFocusDirection direction,
                                  int from_x, int from_y,
                                  int from_width, int from_height,
                                  int to_x, int to_y,
                                  int to_width, int to_height,
                                  int viewport_height, int64_t *score,
                                  bool *in_beam)
{
    int64_t from_cx = (int64_t) from_x * 2 + from_width;
    int64_t from_cy = (int64_t) from_y * 2 + from_height;
    int64_t to_cx = (int64_t) to_x * 2 + to_width;
    int64_t to_cy = (int64_t) to_y * 2 + to_height;
    int64_t primary = 0;
    int64_t secondary = 0;
    bool beam = false;
    if (direction == CONTROLLER_FOCUS_UP
        || direction == CONTROLLER_FOCUS_DOWN) {
        if ((direction == CONTROLLER_FOCUS_UP && to_cy >= from_cy)
            || (direction == CONTROLLER_FOCUS_DOWN && to_cy <= from_cy)) {
            return false;
        }
        primary = to_cy > from_cy ? to_cy - from_cy : from_cy - to_cy;
        int64_t from_right = (int64_t) from_x + from_width;
        int64_t to_right = (int64_t) to_x + to_width;
        beam = to_x < from_right && from_x < to_right;
        if (to_right <= from_x) secondary = from_x - to_right;
        else if (from_right <= to_x) secondary = to_x - from_right;
    } else {
        if ((direction == CONTROLLER_FOCUS_LEFT && to_cx >= from_cx)
            || (direction == CONTROLLER_FOCUS_RIGHT && to_cx <= from_cx)) {
            return false;
        }
        primary = to_cx > from_cx ? to_cx - from_cx : from_cx - to_cx;
        int64_t from_bottom = (int64_t) from_y + from_height;
        int64_t to_bottom = (int64_t) to_y + to_height;
        beam = to_y < from_bottom && from_y < to_bottom;
        if (to_bottom <= from_y) secondary = from_y - to_bottom;
        else if (from_bottom <= to_y) secondary = to_y - from_bottom;
    }
    int64_t off_beam_penalty =
        (int64_t) (viewport_height > 0 ? viewport_height : 272) * 512 + 1;
    *score = primary * 1024 + secondary * 64
             + (beam ? 0 : off_beam_penalty);
    if (in_beam != NULL) *in_beam = beam;
    return true;
}

bool controller_focus_direction(BrowserController *controller,
                                ControllerFocusDirection direction)
{
    size_t count = focus_count(controller);
    if (count == 0) return false;
    switch (direction) {
        case CONTROLLER_FOCUS_UP:
        case CONTROLLER_FOCUS_DOWN:
        case CONTROLLER_FOCUS_LEFT:
        case CONTROLLER_FOCUS_RIGHT:
            break;
        default:
            return false;
    }
    if ((controller->focus_kind == CONTROLLER_FOCUS_LINK
         || controller->focus_kind == CONTROLLER_FOCUS_CONTROL)
        && !resolve_focus_node(controller, retained_focus_node(controller))) {
        /* Keep the semantic identity and old ordinal. The geometric lookup
           below will fall back to sequential movement in this same press;
           clearing here restarted d-pad traversal at a list edge. */
        controller->has_authored_focus_outline = false;
    }
    int from_x = 0, from_y = 0, from_width = 0, from_height = 0;
    if (!controller_focused_rect(controller, &from_x, &from_y,
                                 &from_width, &from_height)) {
        return direction == CONTROLLER_FOCUS_UP
                   || direction == CONTROLLER_FOCUS_LEFT
               ? controller_focus_previous(controller)
               : controller_focus_next(controller);
    }

    const LayoutDocument *layout = &controller->navigation->page.layout;
    LayoutScrollPlacementIndex scrolls;
    layout_scroll_offsets_prepare(layout, &scrolls);
    lxb_dom_node_t *from_node = retained_focus_node(controller);
    bool found = false;
    bool best_in_beam = false;
    bool best_control = false;
    size_t best_index = 0;
    int64_t best_score = INT64_MAX;
    for (size_t kind = 0; kind < 2; kind++) {
        bool control = kind != 0;
        size_t region_count =
            control ? layout->control_count : layout->link_count;
        for (size_t index = 0; index < region_count; index++) {
            lxb_dom_node_t *node = control ? layout->controls[index].node
                                           : layout->links[index].node;
            if (node == NULL || node == from_node) continue;
            int x = 0, y = 0, width = 0, height = 0;
            if (!focus_region_rect(controller, &scrolls, control, index,
                                   true, &x, &y, &width, &height)) continue;
            int64_t score = 0;
            bool in_beam = false;
            if (!focus_candidate_score(
                    direction, from_x, from_y, from_width, from_height,
                    x, y, width, height, controller->viewport_height,
                    &score, &in_beam)) continue;
            /* A target aligned with the requested axis is preferable to any
               diagonal target. Without this tier, a nearer header/search
               control can steal Right from an adjacent card because its
               center distance outweighs the finite off-beam penalty. */
            if (found && best_in_beam && !in_beam) continue;
            if (found && best_in_beam == in_beam && score >= best_score)
                continue;
            best_score = score;
            best_in_beam = in_beam;
            best_control = control;
            best_index = index;
            found = true;
        }
    }
    if (found) {
        size_t flat = best_control
            ? layout->link_count + best_index : best_index;
        return select_flat_focus(controller, flat);
    }
    return direction == CONTROLLER_FOCUS_UP
               || direction == CONTROLLER_FOCUS_LEFT
           ? controller_focus_previous(controller)
           : controller_focus_next(controller);
}

/* ---- Focus moves over a bounded focus layout ---------------------------

   A provisional layout (NavigationPage bounded_focus_region_end) holds its
   links and controls in the complete layout's order up to its traversal
   cut (LayoutDocument preview_cut_*); entries past the cut, and those the
   cut left out, lie at or below region_end (the navigation proved that
   before publishing it). A move is answered by the provisional layout when
   it never consults anything else: these mirror controller_focus_relative
   and controller_focus_direction without moving focus. */
static bool focus_flat_exact(const LayoutDocument *layout, size_t flat)
{
    if (flat < layout->link_count)
        return flat < layout->preview_cut_link_count;
    flat -= layout->link_count;
    return flat < layout->control_count
        && flat < layout->preview_cut_control_count;
}

static bool focus_flat_reveal_within(const BrowserController *controller,
                                     size_t flat, int region_end)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    bool control = flat >= layout->link_count;
    size_t index = control ? flat - layout->link_count : flat;
    int y = 0, height = 0;
    return focus_region_rect(controller, NULL, control, index, false,
                             NULL, &y, NULL, &height)
        && (int64_t) y + height + controller->viewport_height
               <= region_end;
}

static bool focus_current_flat(const BrowserController *controller,
                               size_t *flat, lxb_dom_node_t **node)
{
    *node = NULL;
    if (controller->focus_kind != CONTROLLER_FOCUS_LINK
        && controller->focus_kind != CONTROLLER_FOCUS_CONTROL) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    *node = retained_focus_node(controller);
    bool control = false;
    size_t index = 0;
    if (*node == NULL || !layout_focus_for_node(layout, *node, &control, &index))
        return false;
    *flat = control ? layout->link_count + index : index;
    return focus_flat_exact(layout, *flat);
}

static bool focus_relative_within(const BrowserController *controller,
                                  bool forward, int region_end)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    size_t count = focus_count(controller);
    if (count == 0) return false;
    lxb_dom_node_t *current = NULL;
    size_t at = 0;
    bool had_focus = controller->focus_kind == CONTROLLER_FOCUS_LINK
        || controller->focus_kind == CONTROLLER_FOCUS_CONTROL;
    if (had_focus) {
        if (!focus_current_flat(controller, &at, &current)) return false;
    } else if (!forward) {
        return false; /* starts at the last entry: past the cut */
    }
    /* Never wrap and never cross from links to controls (or back): the
       complete layout has entries past the cut at either seam, and every
       link precedes every control in this order. */
    bool start_in_links = !had_focus || at < layout->link_count;
    size_t candidate = at;
    for (size_t visited = 0; visited < count; visited++) {
        if (forward) {
            candidate = had_focus || visited != 0 ? candidate + 1u : 0u;
            if (candidate >= count
                || (start_in_links && candidate >= layout->link_count))
                return false;
        } else {
            if (candidate == 0 || candidate == layout->link_count)
                return false;
            candidate--;
        }
        if (!focus_flat_exact(layout, candidate)) return false;
        bool control = candidate >= layout->link_count;
        size_t index = control ? candidate - layout->link_count : candidate;
        int width = control ? layout->controls[index].width
                            : layout->links[index].width;
        int height = control ? layout->controls[index].height
                             : layout->links[index].height;
        if (width <= 0 || height <= 0) continue;
        lxb_dom_node_t *node = flat_focus_node(layout, candidate);
        if (node == NULL || (current != NULL && node == current)) continue;
        return focus_flat_reveal_within(controller, candidate, region_end);
    }
    return false;
}

bool controller_focus_move_within(const BrowserController *controller,
                                  bool relative, bool forward,
                                  ControllerFocusDirection direction,
                                  int region_end)
{
    if (controller == NULL || controller->navigation == NULL
        || region_end <= 0) return false;
    if (relative) return focus_relative_within(controller, forward, region_end);
    const LayoutDocument *layout = &controller->navigation->page.layout;
    int from_x = 0, from_y = 0, from_width = 0, from_height = 0;
    if (!controller_focused_rect(controller, &from_x, &from_y,
                                 &from_width, &from_height))
        return focus_relative_within(
            controller, direction == CONTROLLER_FOCUS_DOWN
                || direction == CONTROLLER_FOCUS_RIGHT, region_end);
    if ((int64_t) from_y + from_height >= region_end) return false;
    LayoutScrollPlacementIndex scrolls;
    layout_scroll_offsets_prepare(layout, &scrolls);
    lxb_dom_node_t *from_node = retained_focus_node(controller);
    bool found = false, best_in_beam = false;
    size_t best_flat = 0;
    int64_t best_score = INT64_MAX;
    for (size_t kind = 0; kind < 2; kind++) {
        bool control = kind != 0;
        size_t region_count =
            control ? layout->control_count : layout->link_count;
        for (size_t index = 0; index < region_count; index++) {
            lxb_dom_node_t *node = control ? layout->controls[index].node
                                           : layout->links[index].node;
            if (node == NULL || node == from_node) continue;
            int x = 0, y = 0, width = 0, height = 0;
            if (!focus_region_rect(controller, &scrolls, control, index,
                                   true, &x, &y, &width, &height)) continue;
            size_t flat = control ? layout->link_count + index : index;
            /* An entry laid out past the cut may sit elsewhere in the
               complete layout: it must lie where nothing could prefer it. */
            if (!focus_flat_exact(layout, flat) && y < region_end)
                return false;
            int64_t score = 0;
            bool in_beam = false;
            if (!focus_candidate_score(
                    direction, from_x, from_y, from_width, from_height,
                    x, y, width, height, controller->viewport_height,
                    &score, &in_beam)) continue;
            if (found && best_in_beam && !in_beam) continue;
            if (found && best_in_beam == in_beam && score >= best_score)
                continue;
            best_score = score;
            best_in_beam = in_beam;
            best_flat = flat;
            found = true;
        }
    }
    if (!found)
        return focus_relative_within(
            controller, direction == CONTROLLER_FOCUS_DOWN
                || direction == CONTROLLER_FOCUS_RIGHT, region_end);
    if (!focus_flat_exact(layout, best_flat)
        || !focus_flat_reveal_within(controller, best_flat, region_end))
        return false;
    /* The least score any entry at or below region_end could have. */
    int64_t from_cy = (int64_t) from_y * 2 + from_height;
    int64_t from_bottom = (int64_t) from_y + from_height;
    int64_t penalty = (int64_t) (controller->viewport_height > 0
        ? controller->viewport_height : 272) * 512 + 1;
    switch (direction) {
        case CONTROLLER_FOCUS_UP:
            return true; /* nothing below the focus moves up to it */
        case CONTROLLER_FOCUS_DOWN:
            return best_in_beam
                && best_score < (2 * (int64_t) region_end - from_cy) * 1024;
        case CONTROLLER_FOCUS_LEFT:
        case CONTROLLER_FOCUS_RIGHT:
            return best_in_beam
                || best_score < penalty + ((int64_t) region_end - from_bottom) * 64;
    }
    return false;
}

typedef struct {
    ControllerFocusKind kind;
    size_t index;
    lxb_dom_node_t *node;
    int x;
    int y;
    int width;
    int height;
    /* The scroll containers' offset included in x/y. */
    int scroll_dx;
    int scroll_dy;
    int client_x;
    int client_y;
} ControllerHit;

/* How far scroll containers can move any geometry: placement subtracts a
   subset of the scroll offsets, so it lies between the negated sum of the
   positive offsets and the negated sum of the negative ones (offsets are
   clamped non-negative, so the latter is zero in practice). */
typedef struct {
    int64_t up_x, up_y;
    int64_t down_x, down_y;
    /* How far the stuck sticky ranges move content up and down. */
    int64_t sticky_up, sticky_down;
} ControllerScrollReach;

static void controller_scroll_reach_add(ControllerScrollReach *reach,
                                        const LayoutNodeBox *box)
{
    if (box == NULL) return;
    if (box->scroll_x > 0) reach->up_x += box->scroll_x;
    else reach->down_x -= box->scroll_x;
    if (box->scroll_y > 0) reach->up_y += box->scroll_y;
    else reach->down_y -= box->scroll_y;
}

static ControllerScrollReach controller_scroll_reach(
    const LayoutDocument *layout, const LayoutScrollPlacementIndex *scrolls)
{
    ControllerScrollReach reach = {0, 0, 0, 0, 0, 0};
    /* A complete index lists every box that can hold an offset. */
    if (scrolls->complete) {
        for (size_t i = 0; i < scrolls->count; i++) {
            controller_scroll_reach_add(
                &reach, layout_box_for_node(layout, scrolls->containers[i]));
        }
        return reach;
    }
    for (size_t i = 0; i < layout->node_box_count; i++) {
        controller_scroll_reach_add(&reach, &layout->node_boxes[i]);
    }
    return reach;
}

/* Whether document point (x, y) lands on geometry laid out for node at
   (rx, ry), shifted by shift_y for viewport-fixed content. The scroll
   containers around node move the geometry, and hide whatever of it they
   have scrolled out of their scrollports; on a hit, rx and ry are updated
   to where the reader sees it. */
static bool controller_region_hit(const LayoutDocument *layout,
                                  const LayoutScrollPlacementIndex *scrolls,
                                  ControllerScrollReach reach,
                                  const lxb_dom_node_t *node,
                                  int *rx, int *ry, int width, int height,
                                  int shift_y, int scroll_y, int viewport_height,
                                  int x, int y,
                                  int *scroll_dx, int *scroll_dy)
{
    int left = *rx, top = controller_add_coordinate(*ry, shift_y);
    LayoutScrollPlacement placement;
    *scroll_dx = 0;
    bool sticky_space = shift_y == 0 && layout->sticky_count != 0;
    int64_t sticky_up = sticky_space ? reach.sticky_up : 0;
    int64_t sticky_down = sticky_space ? reach.sticky_down : 0;
    /* Reject what no placement within the reach could bring under the
       point before the sticky and ancestor walks. */
    if ((int64_t) x >= (int64_t) left + width + reach.down_x
        || (int64_t) y >= (int64_t) top + height + reach.down_y + sticky_down
        || (int64_t) x < (int64_t) left - reach.up_x
        || (int64_t) y < (int64_t) top - reach.up_y - sticky_up) return false;
    int sticky = sticky_space
        ? layout_node_sticky_offset(layout, node, scroll_y, viewport_height) : 0;
    top = controller_add_coordinate(top, sticky);
    *scroll_dy = sticky;
    if (layout_node_scroll_placement(layout, scrolls, node, &placement)) {
        int clip_y = y - shift_y;
        if ((placement.clipped_x
             && (x < placement.clip_left || x >= placement.clip_right))
            || (placement.clipped_y
                && (clip_y < placement.clip_top
                    || clip_y >= placement.clip_bottom))) return false;
        left = controller_add_coordinate(left, placement.dx);
        top = controller_add_coordinate(top, placement.dy);
        *scroll_dx = placement.dx;
        *scroll_dy = controller_add_coordinate(placement.dy, sticky);
    }
    if ((int64_t) x < left || (int64_t) x >= (int64_t) left + width
        || (int64_t) y < top || (int64_t) y >= (int64_t) top + height)
        return false;
    *rx = left;
    *ry = top;
    return true;
}

static unsigned controller_pointer_order(const LayoutDocument *layout,
                                         const LayoutNodeBox *box)
{
    unsigned order = layout_box_pointer_order(box);
    const lxb_dom_node_t *node = box->node->parent;
    for (unsigned depth = 0; order == 0 && node != NULL && depth < 64;
         depth++, node = node->parent) {
        const LayoutNodeBox *parent = layout_box_for_node(layout, node);
        if (parent != NULL) order = layout_box_pointer_order(parent);
    }
    return order;
}

static ControllerScrollReach prepare_hit_regions(const LayoutDocument *layout,
    LayoutScrollPlacementIndex *scrolls, int scroll_y, int height)
{
    layout_scroll_placement_prepare(layout, scrolls);
    ControllerScrollReach reach = controller_scroll_reach(layout, scrolls);
    /* A node's sticky offset is 0 or one of its ranges' offsets. */
    for (size_t i = 0; i < layout->sticky_count; i++) {
        int offset = layout_sticky_offset(layout, &layout->sticky_ranges[i],
                                          scroll_y, height);
        if (offset > reach.sticky_down) reach.sticky_down = offset;
        if (-(int64_t) offset > reach.sticky_up) reach.sticky_up = -(int64_t) offset;
    }
    return reach;
}

const ImageResource *controller_inspectable_image(const DrawCommand *draw)
{
    const ImageResource *image = draw->type == DRAW_IMAGE ? draw->image : NULL;
    if (!image || !image->node || !image->pixels || image->is_background ||
        image->is_canvas || image->is_mask || image->adopted_surface ||
        image->request_replaced || image->width <= 0 || image->height <= 0 ||
        draw->width < 24 || draw->height < 24 ||
        !document_element_name_is(image->node, "img")) return NULL;
    int w = image_resource_intrinsic_width(image), h = image_resource_intrinsic_height(image);
    return w >= 8 && h >= 8 && w <= 65535 && h <= 65535 ? image : NULL;
}

/* A non-activating hit uses the same placement, clipping and sticky ranges
   as a pointer event, but targets the painted image within a link. */
size_t controller_image_target(const BrowserController *controller,
                               bool pointing, int device_x, int device_y)
{
    if (!controller || !controller->navigation) return SIZE_MAX;
    const NavigationSession *session = controller->navigation;
    const NavigationEntry *entry = navigation_current(session);
    if (!entry || !session->page.loaded) return SIZE_MAX;
    const LayoutDocument *layout = &session->page.layout;
    const lxb_dom_node_t *focused = pointing ? NULL : controller_focused_node(controller);
    if (!pointing && (!focused || (controller->focus_kind != CONTROLLER_FOCUS_LINK
        && controller->focus_kind != CONTROLLER_FOCUS_POINTER))) return SIZE_MAX;
    LayoutScrollPlacementIndex scrolls;
    ControllerScrollReach reach = {0};
    int x = 0, y = 0;
    if (pointing) {
        x = viewport_device_to_css(&layout->viewport, device_x);
        y = controller_add_coordinate(viewport_device_to_css(&layout->viewport, device_y),
                                      entry->scroll_y);
        reach = prepare_hit_regions(layout, &scrolls, entry->scroll_y,
                                    controller->viewport_height);
    }
    for (size_t i = layout->count; i-- > 0;) {
        const DrawCommand *cmd = &layout->commands[i];
        const ImageResource *image = controller_inspectable_image(cmd);
        if (!image) continue;
        if (!pointing) {
            const lxb_dom_node_t *node = image->node;
            for (unsigned depth = 0; node && depth < 64; ++depth, node = node->parent)
                if (node == focused) return i;
            continue;
        }
        int left = cmd->x, top = cmd->y, dx, dy;
        int shift = layout->command_flags && (layout->command_flags[i] & LAYOUT_COMMAND_FIXED)
            ? entry->scroll_y : 0;
        if (controller_region_hit(layout, &scrolls, reach, image->node, &left, &top,
            cmd->width, cmd->height, shift, entry->scroll_y, controller->viewport_height,
            x, y, &dx, &dy)) return i;
    }
    return SIZE_MAX;
}

static bool controller_hit_test(const BrowserController *controller,
                                int device_x, int device_y,
                                ControllerHit *hit)
{
    if (controller == NULL || controller->navigation == NULL || hit == NULL
        || !controller->navigation->page.loaded) return false;
    const NavigationEntry *entry = navigation_current(controller->navigation);
    const LayoutDocument *layout = &controller->navigation->page.layout;
    int x = viewport_device_to_css(&layout->viewport, device_x);
    int client_y = viewport_device_to_css(&layout->viewport, device_y);
    int scroll_y = entry == NULL ? 0 : entry->scroll_y;
    int y = client_y + scroll_y;
    memset(hit, 0, sizeof(*hit));
    hit->client_x = x;
    hit->client_y = client_y;
    LayoutScrollPlacementIndex scrolls;
    ControllerScrollReach reach = prepare_hit_regions(layout, &scrolls, scroll_y,
                                                       controller->viewport_height);
    /* Later-painted overlapping regions are hit first. */
    unsigned best_order = 0;
    for (size_t i = layout->control_count; i-- > 0;) {
        const ControlRegion *region = &layout->controls[i];
        int region_x = region->x, region_y = region->y;
        int fixed_dy = 0, shift_y = 0;
        if (fixed_region_offset(layout, true, i, controller->viewport_height,
                                scroll_y, &fixed_dy)) {
            shift_y = fixed_dy + scroll_y;
        }
        if (!controller_region_hit(layout, &scrolls, reach, region->node,
                                   &region_x, &region_y, region->width,
                                   region->height, shift_y, scroll_y,
                                   controller->viewport_height, x, y,
                                   &hit->scroll_dx, &hit->scroll_dy))
            continue;
        hit->kind = CONTROLLER_FOCUS_CONTROL;
        hit->index = i;
        hit->node = region->node;
        hit->x = region_x;
        hit->y = region_y;
        hit->width = region->width;
        hit->height = region->height;
#ifdef TILEFINCH_HOST_VIEWS
        /* A frame is a surface, not an always-on-top input. A divider
           or other stacking context painted above it owns the pointer. */
        if (region->type == CONTROL_FRAME && layout->node_index != NULL
            && layout->node_index_count == layout->node_box_count) {
            const LayoutNodeBox *box = layout_box_for_node(layout, hit->node);
            if (box) {
                best_order = controller_pointer_order(layout, box);
                break;
            }
        }
#endif
        return true;
    }
    for (size_t i = hit->node ? 0 : layout->link_count; i-- > 0;) {
        const LinkRegion *region = &layout->links[i];
        int region_x = region->x, region_y = region->y;
        int fixed_dy = 0, shift_y = 0;
        if (fixed_region_offset(layout, false, i, controller->viewport_height,
                                scroll_y, &fixed_dy)) {
            shift_y = fixed_dy + scroll_y;
        }
        if (!controller_region_hit(layout, &scrolls, reach, region->node,
                                   &region_x, &region_y, region->width,
                                   region->height, shift_y, scroll_y,
                                   controller->viewport_height, x, y,
                                   &hit->scroll_dx, &hit->scroll_dy))
            continue;
        hit->kind = CONTROLLER_FOCUS_LINK;
        hit->index = i;
        hit->node = region->node;
        hit->x = region_x;
        hit->y = region_y;
        hit->width = region->width;
        hit->height = region->height;
        return true;
    }
    /* A fixed pane may contain overlapping layers (e.g. a dialog) even
       when no element opts out of pointer events. Otherwise keep the
       first-hit fast path until a pointer-transparent layer is crossed. */
    bool through_layer = hit->node || layout->fixed_count != 0;
    const bool have_order = layout->node_index != NULL
        && layout->node_index_count == layout->node_box_count;
    for (size_t at = 0; at < layout->node_box_count; at++) {
        const LayoutNodeBox *box = &layout->node_boxes[at];
        if (box->node == NULL || box->width <= 0 || box->height <= 0)
            continue;
        int box_x = box->x, box_y = box->y;
        int dx = 0, dy = 0;
        if (!controller_region_hit(layout, &scrolls, reach, box->node,
                                   &box_x, &box_y, box->width, box->height,
                                   0, scroll_y, controller->viewport_height, x, y,
                                   &dx, &dy))
            continue;
        if (box->pointer_events_none) {
            through_layer = true;
            continue;
        }
        if (through_layer) {
            unsigned order = controller_pointer_order(layout, box);
            if (hit->node != NULL && order <= best_order) continue;
            best_order = order;
        }
        hit->kind = CONTROLLER_FOCUS_POINTER;
        hit->node = box->node;
        hit->x = box_x;
        hit->y = box_y;
        hit->width = box->width;
        hit->height = box->height;
        hit->scroll_dx = dx;
        hit->scroll_dy = dy;
        if (!through_layer || !have_order) return true;
    }
    if (hit->node != NULL) return true;
    hit->scroll_dx = hit->scroll_dy = 0;
    return false;
}

ControllerFocusKind controller_inspect_at(const BrowserController *controller,
                                          int x, int y, size_t *index)
{
    ControllerHit hit;
    if (!index || !controller_hit_test(controller, x, y, &hit)) return CONTROLLER_FOCUS_NONE;
    *index = hit.index;
    return hit.kind;
}

static bool controller_select_hit(BrowserController *controller,
                                  const ControllerHit *hit,
                                  bool synchronize)
{
    controller->has_authored_focus_outline = false;
    if (hit->kind == CONTROLLER_FOCUS_LINK) {
        if (!retain_link_focus(controller, hit->index)) return false;
        controller->pointer_node = NULL;
    } else {
        controller->focus_kind = hit->kind;
        controller->focus_index = hit->index;
        clear_link_focus_identity(controller);
        retain_focus_node(controller, hit->node);
        controller->pointer_node =
            hit->kind == CONTROLLER_FOCUS_POINTER ? hit->node : NULL;
        if (controller->pointer_node != NULL) {
            /* Laid-out geometry: controller_focused_rect presents it
               through the scroll containers as they are when asked. */
            controller->pointer_x = hit->x - hit->scroll_dx;
            controller->pointer_y = hit->y - hit->scroll_dy;
            controller->pointer_width = hit->width;
            controller->pointer_height = hit->height;
        }
    }
    controller->focus_moves++;
    /* A physical pointer already hit a visible point. Revealing its whole
       box here scrolls clipped maps and oversized targets underneath the
       cursor before their mousedown handler receives the input. The
       directional handoff (focus_at) still reveals its keyboard target. */
    if (!synchronize) return true;
    if (hit->kind != CONTROLLER_FOCUS_POINTER
        && !synchronize_dom_focus(controller, hit->node)) return false;
    return controller_reveal_focus(controller);
}

bool controller_focus_at(BrowserController *controller, int x, int y)
{
    ControllerHit hit;
    return controller_hit_test(controller, x, y, &hit)
        && controller_select_hit(controller, &hit, true);
}

/* Only presses and releases gain an empty-area target. Hover, keyboard
   focus and inspection still require a box. Use the same fallback when
   checking a tap again after the page has handled touchend. */
static bool controller_event_hit(BrowserController *c, ControllerPointerPhase phase,
                                 int x, int y, ControllerHit *hit)
{
    if (controller_hit_test(c, x, y, hit)) return true;
    if (phase != CONTROLLER_POINTER_DOWN && phase != CONTROLLER_POINTER_UP)
        return false;
    const NavigationPage *page = &c->navigation->page;
    if (!page->loaded || !page->document.html || hit->client_x < 0 ||
        hit->client_x >= page->layout.viewport.css_width || hit->client_y < 0 ||
        hit->client_y >= c->viewport_height) return false;
    lxb_dom_element_t *root = lxb_dom_document_element(&page->document.html->dom_document);
    if (!root) return false;
    const NavigationEntry *entry = navigation_current(c->navigation);
    hit->kind = CONTROLLER_FOCUS_POINTER;
    hit->node = lxb_dom_interface_node(root);
    hit->width = page->layout.viewport.css_width;
    hit->height = (entry ? entry->scroll_y : 0) + c->viewport_height;
    return true;
}

#ifdef TILEFINCH_MULTITOUCH
bool controller_contact(BrowserController *c, unsigned id, ControllerPointerPhase phase,
                        int x, int y, bool tap, bool *claimed, bool *activate)
{
    NavigationSession *nav = c->navigation;
    ControllerHit hit;
    bool found = controller_event_hit(c, phase, x, y, &hit);
    const NavigationEntry *entry = navigation_current(nav);
    int dx = found ? hit.client_x - hit.x : 0;
    int dy = found ? hit.client_y + (entry ? entry->scroll_y : 0) - hit.y : 0;
    if (nav->page.runtime && !nav->page.basic_presentation) {
        long handle = tap && found ? controller_node_snapshot_handle(c, hit.node) : 0;
        /* Phases 10..13 use the final argument for a bounded pointer ID.
           Empty hits still need to reach the original contact target. */
        if (!navigation_dispatch_node_pointer(nav, found ? hit.node : NULL, 9u + phase,
                                              hit.client_x, hit.client_y, dx, dy, id)) return false;
        *claimed = nav->page.script_result.last_event_cancelled;
        if (!tap || *claimed || !handle || !nav->page.runtime) return true;
        /* Do not click through after a touchend handler replaces the target. */
        if (!controller_event_hit(c, phase, x, y, &hit) ||
            hit.node != controller_node_snapshot_resolve(c, handle, NULL)) return true;
    }
    if (tap && found && controller_select_hit(c, &hit, false)) {
        c->pointer_click_x = hit.client_x;
        c->pointer_click_y = hit.client_y;
        c->pointer_click_offset_x = dx;
        c->pointer_click_offset_y = dy;
        c->touch_click = c->pointer_click_pending = *activate = true;
    }
    return true;
}
#endif

bool controller_pointer_event(BrowserController *controller,
                              ControllerPointerPhase phase,
                              int x, int y, bool *activate)
{
    if (activate != NULL) *activate = false;
    if (controller == NULL || controller->navigation == NULL
        || !controller->navigation->page.loaded) return false;
    ControllerHit hit;
    bool have_hit = controller_event_hit(controller, phase, x, y, &hit);
    const LayoutDocument *layout = &controller->navigation->page.layout;
    int client_x = hit.client_x, client_y = hit.client_y;
    int offset_x = 0, offset_y = 0;
    if (have_hit) {
        const NavigationEntry *entry =
            navigation_current(controller->navigation);
        offset_x = hit.client_x - hit.x;
        offset_y = hit.client_y + (entry == NULL ? 0 : entry->scroll_y)
                   - hit.y;
    }
    NavigationSession *navigation = controller->navigation;
    if (phase == CONTROLLER_POINTER_MOVE) {
        if (controller->pointer_resize_active) return true;
        retain_pointer_hover_node(controller, have_hit ? hit.node : NULL);
        if (navigation->page.runtime == NULL) return true;
        return navigation_dispatch_node_pointer(
            navigation, have_hit ? hit.node : NULL, 1,
            have_hit ? hit.client_x : client_x,
            have_hit ? hit.client_y : client_y,
            offset_x, offset_y,
            controller->pointer_down_active ? 1u : 0u);
    }
    if (phase == CONTROLLER_POINTER_DOWN) {
#ifdef TILEFINCH_MULTITOUCH
        controller->touch_click = false;
#endif
        controller->pointer_click_pending = false;
        retain_pointer_down_node(controller, NULL);
        if (!have_hit || !controller_select_hit(controller, &hit, false)) {
            return true;
        }
        retain_pointer_down_node(controller, hit.node);
        if (!controller->pointer_down_active) return false;
        if (hit.kind == CONTROLLER_FOCUS_CONTROL
            && hit.index < layout->control_count
            && layout->controls[hit.index].type == CONTROL_RESIZE) {
            const LayoutNodeBox *box = layout_box_for_node(layout, hit.node);
            char resize[32] = "";
            if (box != NULL && style_retained_property_value(
                    &navigation->page.stylesheet, hit.node,
                    "resize", sizeof("resize") - 1u,
                    resize, sizeof(resize))) {
                controller->pointer_resize_mode =
                    strcasecmp(resize, "both") == 0 ? STYLE_RESIZE_BOTH
                    : ((strcasecmp(resize, "horizontal") == 0
                        || strcasecmp(resize, "inline") == 0)
                       ? STYLE_RESIZE_HORIZONTAL
                       : ((strcasecmp(resize, "vertical") == 0
                           || strcasecmp(resize, "block") == 0)
                          ? STYLE_RESIZE_VERTICAL : STYLE_RESIZE_NONE));
                controller->pointer_resize_active =
                    controller->pointer_resize_mode != STYLE_RESIZE_NONE;
                controller->pointer_resize_start_x = client_x;
                controller->pointer_resize_start_y = client_y;
                controller->pointer_resize_start_width = box->width;
                controller->pointer_resize_start_height = box->height;
            }
            return true;
        }
        if (navigation->page.runtime != NULL
            && !navigation_dispatch_node_pointer(
                navigation, hit.node, 2, hit.client_x, hit.client_y,
                offset_x, offset_y, 1)) {
            retain_pointer_down_node(controller, NULL);
            return false;
        }
        return true;
    }
    lxb_dom_node_t *down = retained_pointer_down_node(controller);
    if (phase == CONTROLLER_POINTER_CANCEL) {
        bool ok = down == NULL || navigation->page.runtime == NULL
            || navigation_dispatch_node_pointer(
                navigation, down, 4, client_x, client_y, 0, 0, 0);
        retain_pointer_down_node(controller, NULL);
        controller->pointer_resize_active = false;
        controller->pointer_click_pending = false;
        return ok;
    }
    if (phase != CONTROLLER_POINTER_UP) return false;
    if (controller->pointer_resize_active) {
        lxb_dom_node_t *resize_node = down;
        int width = controller->pointer_resize_start_width;
        int height = controller->pointer_resize_start_height;
        if (controller->pointer_resize_mode == STYLE_RESIZE_BOTH
            || controller->pointer_resize_mode == STYLE_RESIZE_HORIZONTAL) {
            width += client_x - controller->pointer_resize_start_x;
        }
        if (controller->pointer_resize_mode == STYLE_RESIZE_BOTH
            || controller->pointer_resize_mode == STYLE_RESIZE_VERTICAL) {
            height += client_y - controller->pointer_resize_start_y;
        }
        if (width < 40) width = 40;
        if (height < 24) height = 24;
        int maximum_width = layout->viewport.css_width > 0
            ? layout->viewport.css_width * 2 : 960;
        int maximum_height = layout->viewport.css_height > 0
            ? layout->viewport.css_height * 3 : 816;
        if (width > maximum_width) width = maximum_width;
        if (height > maximum_height) height = maximum_height;
        controller->pointer_resize_active = false;
        retain_pointer_down_node(controller, NULL);
        controller->pointer_click_pending = false;
        if (resize_node == NULL
            || !document_control_resize_set(
                &navigation->page.document, resize_node, width, height)
            || !navigation_relayout(navigation)
            || !resolve_focus_node(controller, resize_node)) return false;
        return controller_reveal_focus(controller);
    }
    lxb_dom_node_t *up = have_hit ? hit.node : down;
    bool same = down != NULL && have_hit && up == down;
    bool ok = up == NULL || navigation->page.runtime == NULL
        || navigation_dispatch_node_pointer(
            navigation, up, 3,
            have_hit ? hit.client_x : client_x,
            have_hit ? hit.client_y : client_y,
            offset_x, offset_y, 0);
    retain_pointer_down_node(controller, NULL);
    controller->pointer_click_pending = same && ok;
    controller->pointer_click_x = have_hit ? hit.client_x : client_x;
    controller->pointer_click_y = have_hit ? hit.client_y : client_y;
    controller->pointer_click_offset_x = offset_x;
    controller->pointer_click_offset_y = offset_y;
    if (activate != NULL) *activate = controller->pointer_click_pending;
    return ok;
}

void controller_pointer_discard_click(BrowserController *controller)
{
    if (controller != NULL) controller->pointer_click_pending = false;
}

/* One phase of an Enter press (7: focus, keydown and keypress; 8: keyup),
   as navigation reports it. */
static ControllerActivationOutcome controller_dispatch_enter_phase(
    BrowserController *controller, lxb_dom_node_t *node, unsigned phase)
{
    NavigationSession *navigation = controller->navigation;
    if (navigation->page.runtime == NULL
        || controller_node_in_native_basic_root(controller, node))
        return CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE;
    if (!navigation_dispatch_node_pointer(navigation, node, phase,
                                          0, 0, 0, 0, 0)) {
        if (!navigation->page.loaded)
            return CONTROLLER_ACTIVATION_RUNTIME_FAILED;
        return !navigation->page.script_result.event_dispatch_entered
            ? CONTROLLER_ACTIVATION_RUNTIME_REFUSED
            : CONTROLLER_ACTIVATION_RUNTIME_FAILED;
    }
    return navigation->page.script_result.last_event_cancelled
        ? CONTROLLER_ACTIVATION_CANCELLED
        : CONTROLLER_ACTIVATION_DELIVERED;
}

/* X's keydown and keypress on NODE. Its keyup is owed until the press's
   defaults have run (controller_enter_up). */
static ControllerActivationOutcome controller_enter_down(
    BrowserController *controller, lxb_dom_node_t *node)
{
    long handle = controller_node_snapshot_handle(controller, node);
    ControllerActivationOutcome key =
        controller_dispatch_enter_phase(controller, node, 7u);
    if (key == CONTROLLER_ACTIVATION_DELIVERED
        || key == CONTROLLER_ACTIVATION_CANCELLED) {
        controller->enter_release_pending = true;
        controller->enter_release_handle = handle;
        controller->enter_release_runtime = controller->navigation->page.runtime;
    }
    return key;
}

/* The owed keyup, in the realm that saw the keydown: at the pressed node,
   or at the document when the page removed it. */
static void controller_enter_up(BrowserController *controller)
{
    if (!controller->enter_release_pending) return;
    controller->enter_release_pending = false;
    NavigationSession *navigation = controller->navigation;
    ScriptRuntime *runtime = navigation->page.runtime;
    if (runtime == NULL || !navigation->page.loaded
        || (const void *) runtime != controller->enter_release_runtime) return;
    lxb_dom_node_t *node = controller->enter_release_handle == 0 ? NULL
        : script_runtime_node_handle_resolve_connected(
              runtime, controller->enter_release_handle);
    if (node == NULL && navigation->page.document.html != NULL)
        node = lxb_dom_interface_node(navigation->page.document.html);
    if (node != NULL)
        (void) controller_dispatch_enter_phase(controller, node, 8u);
}

/* ENTER_KEY: the user pressed X on NODE, so the page sees an Enter press
   around the click. Otherwise the click alone (implicit submission's
   default button), unless a completed cursor press is pending, which
   delivers the pointer's click. */
static ControllerActivationOutcome controller_dispatch_activation(
    BrowserController *controller, lxb_dom_node_t *node, bool enter_key)
{
    NavigationSession *navigation = controller->navigation;
    bool click_only = controller->pointer_click_pending;
    controller->pointer_click_pending = false;
    if (node == NULL) return CONTROLLER_ACTIVATION_NOT_DISPATCHED;
    if (document_element_name_is(node, "iframe")) {
        bool frame_activated = click_only
            ? navigation_activate_frame_at(
                  navigation, node, controller->pointer_click_offset_x,
                  controller->pointer_click_offset_y)
            : navigation_activate_frame(navigation, node);
        if (frame_activated)
            return CONTROLLER_ACTIVATION_DELIVERED;
        return navigation->page.loaded
            ? CONTROLLER_ACTIVATION_RUNTIME_REFUSED
            : CONTROLLER_ACTIVATION_RUNTIME_FAILED;
    }
    /* Basic is a native, action-preserving projection of the raw document.
       It must not be intercepted by delegated handlers left in the author
       realm, nor should those handlers be able to mutate a GET clone into a
       side-effecting submission between admission and the native sink. */
    if (controller_node_in_native_basic_root(controller, node))
        return CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE;
    if (navigation->page.runtime == NULL)
        return CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE;
    if (enter_key && !click_only) {
        /* Keydown and keypress, then the click unless either was
           cancelled; a handler that removed the element leaves nothing to
           click, as the press then activates nothing. */
        long handle = controller_node_snapshot_handle(controller, node);
        ControllerActivationOutcome key =
            controller_enter_down(controller, node);
        if (key != CONTROLLER_ACTIVATION_DELIVERED) return key;
        node = controller_node_snapshot_resolve(controller, handle, node);
        if (node == NULL) return CONTROLLER_ACTIVATION_CANCELLED;
    }
    unsigned click_source = 0;
#ifdef TILEFINCH_MULTITOUCH
    if (controller->touch_click) click_source = 2;
    controller->touch_click = false;
#endif
    bool dispatched = click_only
        ? navigation_dispatch_node_pointer(
              navigation, node, 5, controller->pointer_click_x,
              controller->pointer_click_y,
              controller->pointer_click_offset_x,
              controller->pointer_click_offset_y, click_source)
        : navigation_dispatch_node_pointer(navigation, node, 0,
                                           0, 0, 0, 0, 0);
    if (!dispatched) {
        if (!navigation->page.loaded)
            return CONTROLLER_ACTIVATION_RUNTIME_FAILED;
        return !navigation->page.script_result.event_dispatch_entered
            ? CONTROLLER_ACTIVATION_RUNTIME_REFUSED
            : CONTROLLER_ACTIVATION_RUNTIME_FAILED;
    }
    return navigation->page.script_result.last_event_cancelled
        ? CONTROLLER_ACTIVATION_CANCELLED
        : CONTROLLER_ACTIVATION_DELIVERED;
}

bool controller_commit_pointer_click(BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    if (!controller->pointer_click_pending) return true;
    lxb_dom_node_t *node = retained_focus_node(controller);
    if (node == NULL) {
        controller->pointer_click_pending = false;
        return true;
    }
    ControllerActivationOutcome outcome =
        controller_dispatch_activation(controller, node, false);
    return outcome != CONTROLLER_ACTIVATION_NOT_DISPATCHED
        && outcome != CONTROLLER_ACTIVATION_RUNTIME_FAILED;
}

typedef enum {
    CONTROLLER_NATIVE_DEFAULT_NONE = 0,
    CONTROLLER_NATIVE_DEFAULT_CHANGED,
    CONTROLLER_NATIVE_DEFAULT_FAILED
} ControllerNativeDefaultResult;

static bool controller_native_default_refresh_changed(
    BrowserController *controller, lxb_dom_node_t *changed)
{
    if (controller == NULL
        || !document_refresh(&controller->navigation->page.document)) return false;
    /* Native control defaults mutate attributes without a script journal.
       An empty journal is not evidence that cached styles remain valid:
       details/open also changes the UA display of every non-summary child,
       and author selectors can observe checked/selected/value changes. */
    if (changed != NULL) {
        layout_reuse_cache_invalidate_node(
            controller->navigation->page.layout_reuse, changed, false);
        layout_reuse_cache_flush_invalidations(controller->navigation->page.layout_reuse);
    } else layout_reuse_cache_reset(controller->navigation->page.layout_reuse);
    return navigation_relayout(controller->navigation);
}

static bool controller_native_default_refresh(BrowserController *controller)
{
    return controller_native_default_refresh_changed(controller, NULL);
}

/* A checkbox or radio group flipped: only checked-state rules can answer
   differently, so the rest of the page's selector matching replays. */
static bool controller_native_default_refresh_checked(
    BrowserController *controller, lxb_dom_node_t *const *nodes, size_t count)
{
    document_style_changed();
    if (controller == NULL
        || !document_refresh(&controller->navigation->page.document)) return false;
    tilefinch_platform_trace_step("checked-invalidate");
    layout_reuse_cache_invalidate_checked(
        controller->navigation->page.layout_reuse, nodes, count);
    return navigation_relayout(controller->navigation);
}

static lxb_dom_node_t *controller_next_node(lxb_dom_node_t *node,
                                            lxb_dom_node_t *root,
                                            bool skip_shadow)
{
    if (node == NULL) return NULL;
    if (node->first_child != NULL && (!skip_shadow || node == root
        || !document_node_is_shadow_carrier(node))) return node->first_child;
    while (node != NULL && node != root && node->next == NULL)
        node = node->parent;
    return node == NULL || node == root ? NULL : node->next;
}

static bool controller_attribute_set(lxb_dom_node_t *node, const char *name,
                                     const char *value)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) name, strlen(name),
               (const lxb_char_t *) value, strlen(value)) != NULL;
}

static bool controller_attribute_remove(lxb_dom_node_t *node,
                                        const char *name)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && lxb_dom_element_remove_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) name, strlen(name)) == LXB_STATUS_OK;
}

static bool controller_close_native_dialog(BrowserController *controller,
                                           lxb_dom_node_t *form)
{
    lxb_dom_node_t *at = form->parent;
    for (unsigned depth = 0; at != NULL && depth < 256;
         depth++, at = at->parent) {
        if (document_node_is_shadow_carrier(at)) break;
        if (!document_element_name_is(at, "dialog")) continue;
        if (!has_attribute(at, "open")) return true;
        if (!controller_attribute_remove(at, "open")) return false;
        if (controller_native_default_refresh_changed(controller, at)) return true;
        (void) controller_attribute_set(at, "open", "");
        (void) controller_native_default_refresh_changed(controller, at);
        return false;
    }
    return true;
}

static bool controller_same_radio_group(lxb_dom_node_t *left,
                                        lxb_dom_node_t *right,
                                        lxb_dom_node_t *owner)
{
    if (left == NULL || right == NULL || !document_element_name_is(right, "input")
        || !attribute_is(right, "type", "radio")) return false;
    size_t left_length = 0, right_length = 0;
    const char *left_name = document_attribute(left, "name", &left_length);
    const char *right_name = document_attribute(
        right, "name", &right_length);
    return left_name != NULL && left_length != 0
        && right_name != NULL && left_length == right_length
        && memcmp(left_name, right_name, left_length) == 0
        && owner == form_owner(right);
}

typedef struct {
    lxb_dom_node_t *node;
    long handle;
    DocumentControlCheckedSnapshot state;
} ControllerChoiceSnapshot;

static bool controller_choice_snapshot(
    BrowserController *controller, lxb_dom_node_t *node,
    ControllerChoiceSnapshot *snapshots, size_t *count)
{
    if (count != NULL) *count = 0;
    if (controller == NULL || node == NULL || snapshots == NULL
        || count == NULL || !document_element_name_is(node, "input")
        || (!attribute_is(node, "type", "checkbox")
            && !attribute_is(node, "type", "radio"))) return true;
    if (!attribute_is(node, "type", "radio")) {
        snapshots[0] = (ControllerChoiceSnapshot) {
            .node = node,
            .handle = controller_node_snapshot_handle(controller, node),
        };
        if (controller->navigation->page.runtime != NULL
            && snapshots[0].handle == 0) return false;
        if (!document_control_checked_snapshot(
                &controller->navigation->page.document, node,
                &snapshots[0].state)) return false;
        *count = 1u;
        return true;
    }
    lxb_dom_node_t *root = lxb_dom_interface_node(
        controller->navigation->page.document.html);
    lxb_dom_node_t *carrier = document_shadow_carrier_containing(node);
    if (carrier != NULL) root = carrier;
    lxb_dom_node_t *owner = form_owner(node);
    size_t visited = 0;
    for (lxb_dom_node_t *at = root;
         at != NULL && visited++ < 65536u;
         at = controller_next_node(at, root, true)) {
        if (at != node && !controller_same_radio_group(node, at, owner)) continue;
        if (*count >= 128u) return false;
        snapshots[*count] = (ControllerChoiceSnapshot) {
            .node = at,
            .handle = controller_node_snapshot_handle(controller, at),
        };
        if (controller->navigation->page.runtime != NULL
            && snapshots[*count].handle == 0) return false;
        if (!document_control_checked_snapshot(
                &controller->navigation->page.document, at,
                &snapshots[*count].state)) return false;
        (*count)++;
    }
    return visited < 65536u;
}

static void controller_choice_restore(
    BrowserController *controller, const ControllerChoiceSnapshot *snapshots,
    size_t count)
{
    for (size_t at = 0; at < count; at++) {
        lxb_dom_node_t *node = controller_node_snapshot_resolve(
            controller, snapshots[at].handle, snapshots[at].node);
        if (node == NULL) continue;
        PocDocument *document = &controller->navigation->page.document;
        const DocumentControlCheckedSnapshot *state = &snapshots[at].state;
        if (!document_control_checked_restore(document, node, state))
            (void) document_control_checked_set(document, node, state->checked_state);
    }
    if (count != 0) {
        document_style_changed();
        (void) controller_native_default_refresh(controller);
    }
}

static ControllerNativeDefaultResult controller_toggle_choice(
    BrowserController *controller, lxb_dom_node_t *node)
{
    bool radio = attribute_is(node, "type", "radio");
    bool checked = document_control_checked(node);
    PocDocument *document = &controller->navigation->page.document;
    if (radio && checked) return CONTROLLER_NATIVE_DEFAULT_NONE;
    if (!radio) {
        DocumentControlCheckedSnapshot state_snapshot = {0};
        if (!document_control_checked_snapshot(
                &controller->navigation->page.document, node,
                &state_snapshot)) return CONTROLLER_NATIVE_DEFAULT_FAILED;
        if (!document_control_checked_set(document, node, checked ? 2 : 3)) {
            (void) document_control_checked_restore(
                &controller->navigation->page.document, node,
                &state_snapshot);
            return CONTROLLER_NATIVE_DEFAULT_FAILED;
        }
        if (controller_native_default_refresh_checked(controller, &node, 1))
            return CONTROLLER_NATIVE_DEFAULT_CHANGED;
        (void) document_control_checked_restore(
            &controller->navigation->page.document, node, &state_snapshot);
        (void) controller_native_default_refresh_checked(controller, &node, 1);
        return CONTROLLER_NATIVE_DEFAULT_FAILED;
    }
    lxb_dom_node_t *root = lxb_dom_interface_node(
        controller->navigation->page.document.html);
    lxb_dom_node_t *carrier = document_shadow_carrier_containing(node);
    if (carrier != NULL) root = carrier;
    lxb_dom_node_t *owner = form_owner(node);
    lxb_dom_node_t *members[128];
    DocumentControlCheckedSnapshot state_snapshots[128];
    size_t member_count = 0;
    size_t visited = 0;
    for (lxb_dom_node_t *at = root;
         at != NULL && visited++ < 65536u;
         at = controller_next_node(at, root, true)) {
        if (at == node || controller_same_radio_group(node, at, owner)) {
            if (member_count >= 128u)
                return CONTROLLER_NATIVE_DEFAULT_FAILED;
            members[member_count] = at;
            if (!document_control_checked_snapshot(
                    &controller->navigation->page.document, at,
                    &state_snapshots[member_count])) {
                return CONTROLLER_NATIVE_DEFAULT_FAILED;
            }
            member_count++;
        }
    }
    if (visited >= 65536u) return CONTROLLER_NATIVE_DEFAULT_FAILED;
    /* Restore every earlier override without allocation on Budget refusal.
       Do not dirty or allocate a record for an already-unselected peer. */
    for (size_t at = 0; at < member_count; at++) {
        bool target = members[at] == node;
        if (!target && !document_control_checked(members[at])) continue;
        int state = target ? 3 : (state_snapshots[at].checked_state >= 2 ? 2 : 0);
        if (document_control_checked_set(document, members[at], state))
            continue;
        for (size_t rollback = 0; rollback <= at; rollback++) {
            (void) document_control_checked_restore(
                &controller->navigation->page.document, members[rollback],
                &state_snapshots[rollback]);
        }
        return CONTROLLER_NATIVE_DEFAULT_FAILED;
    }
    if (controller_native_default_refresh_checked(
            controller, members, member_count))
        return CONTROLLER_NATIVE_DEFAULT_CHANGED;
    for (size_t at = 0; at < member_count; at++) {
        (void) document_control_checked_restore(
            &controller->navigation->page.document, members[at],
            &state_snapshots[at]);
    }
    (void) controller_native_default_refresh_checked(
        controller, members, member_count);
    return CONTROLLER_NATIVE_DEFAULT_FAILED;
}

static size_t controller_select_options(lxb_dom_node_t *select,
                                       lxb_dom_node_t **options)
{
    size_t count = 0, visited = 0;
    for (lxb_dom_node_t *at = select->first_child;
         at != NULL && visited++ < 1024u;) {
        if (document_element_name_is(at, "option")) {
            if (count >= 128u) return SIZE_MAX;
            options[count] = at;
            count++;
        }
        if (at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != NULL && at != select && at->next == NULL)
            at = at->parent;
        if (at == NULL || at == select) break;
        at = at->next;
    }
    return visited >= 1024u ? SIZE_MAX : count;
}

static void controller_select_restore_markers(lxb_dom_node_t **options,
                                              const char *previous, size_t count)
{
    for (size_t at = 0; at < count; at++) {
        if (previous[at] == 0)
            (void) controller_attribute_remove(options[at], "data-tilefinch-option-selected");
        else
            (void) controller_attribute_set(options[at], "data-tilefinch-option-selected",
                                           previous[at] == 2 ? "true" : "false");
    }
}

static bool controller_select_apply(lxb_dom_node_t **options, size_t count,
                                     const char *state, char *previous)
{
    for (size_t at = 0; at < count; at++) {
        size_t n = 0;
        const char *marker = document_attribute(options[at], "data-tilefinch-option-selected", &n);
        if (state[at] != '0' && state[at] != '1') return false;
        if (marker != NULL && !((n == 4 && !memcmp(marker, "true", 4))
            || (n == 5 && !memcmp(marker, "false", 5)))) return false;
        previous[at] = marker == NULL ? 0 : n == 4 ? 2 : 1;
    }
    for (size_t at = 0; at < count; at++) {
        if (!controller_attribute_set(options[at], "data-tilefinch-option-selected",
                                       state[at] == '1' ? "true" : "false")) {
            controller_select_restore_markers(options, previous, at);
            return false;
        }
    }
    return true;
}

static size_t controller_select_history_state(lxb_dom_node_t *select, char *state,
                                               size_t length, bool restore, bool edited_only)
{
    lxb_dom_node_t *options[128];
    char previous[128];
    if (!document_element_name_is(select, "select") || state == NULL) return 0;
    size_t count = controller_select_options(select, options);
    if (count == 0 || count > 128u || (restore ? count != length : count > length)) return 0;
    if (!restore) {
        bool dirty = false;
        for (size_t at = 0; at < count; at++) {
            state[at] = document_option_selected(options[at]) ? '1' : '0';
            dirty |= edited_only && has_attribute(options[at], "data-tilefinch-option-selected");
        }
        return !edited_only || dirty ? count : 0;
    }
    bool changed = false;
    for (size_t at = 0; at < count; at++) {
        if (state[at] != '0' && state[at] != '1') return SIZE_MAX;
        size_t n = 0;
        const char *marker = document_attribute(options[at], "data-tilefinch-option-selected", &n);
        if (marker != NULL && !((n == 4 && !memcmp(marker, "true", 4))
            || (n == 5 && !memcmp(marker, "false", 5)))) return SIZE_MAX;
        changed |= document_option_selected(options[at]) != (state[at] == '1');
    }
    /* A successful history no-op must not allocate selectedness markers or
       force the caller to rebuild an already-correct label and focus map. */
    if (!changed) return 0;
    return controller_select_apply(options, count, state, previous) ? count : SIZE_MAX;
}

size_t controller_select_history(lxb_dom_node_t *select, char *state,
                                 size_t length, bool restore)
{
    return controller_select_history_state(select, state, length, restore, false);
}

size_t controller_select_history_edited(lxb_dom_node_t *select, char *state,
                                       size_t length)
{
    return controller_select_history_state(select, state, length, false, true);
}

static uint64_t controller_select_option_key(lxb_dom_node_t *option)
{
    size_t n = 0;
    const char *value = document_attribute(option, "value", &n);
    uint64_t key = UINT64_C(14695981039346656037);
    if (value != NULL) {
        if (n > 4096u) return 0;
        for (size_t i = 0; i < n; i++)
            key = (key ^ (unsigned char)value[i]) * UINT64_C(1099511628211);
    } else {
        /* Like form submission, option text is the value when the
           attribute is absent. Do not distinguish its spelling here. */
        size_t visited = 0, bytes = 0;
        for (lxb_dom_node_t *at = option->first_child; at != NULL;
             at = controller_next_node(at, option, true)) {
            if (++visited > 128u) return 0;
            const char *text = document_text_data(at, &n);
            if (text == NULL) continue;
            if (n > 4096u - bytes) return 0;
            for (size_t i = 0; i < n; i++)
                key = (key ^ (unsigned char)text[i]) * UINT64_C(1099511628211);
            bytes += n;
        }
    }
    return key ? key : 1u;
}

/* A multiple selection is a positional bitmap. Never replay it over a
   different list of option values. */
uint64_t controller_select_history_order(lxb_dom_node_t *select)
{
    lxb_dom_node_t *options[128];
    size_t count = controller_select_options(select, options);
    if (count == SIZE_MAX) return 0;
    uint64_t order = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < count; i++) {
        uint64_t key = controller_select_option_key(options[i]);
        if (!key) return 0;
        order = (order ^ key) * UINT64_C(1099511628211);
    }
    return order ? order : 1;
}

uint64_t controller_select_history_choice(lxb_dom_node_t *select)
{
    if (!document_node_is_tag(select, LXB_TAG_SELECT)
        || has_attribute(select, "multiple")) return 0;
    lxb_dom_node_t *options[128];
    size_t count = controller_select_options(select, options);
    if (count == SIZE_MAX) return 0;
    uint64_t choice = 0;
    for (size_t at = 0; at < count; at++) {
        if (!has_attribute(options[at], "data-tilefinch-option-selected")
            || !document_option_selected(options[at])) continue;
        if (choice != 0) return 0;
        choice = controller_select_option_key(options[at]);
        if (choice == 0) return 0;
    }
    return choice;
}

size_t controller_select_restore_choice(lxb_dom_node_t *select, uint64_t choice)
{
    if (!document_node_is_tag(select, LXB_TAG_SELECT) || choice == 0
        || has_attribute(select, "multiple")) return 0;
    lxb_dom_node_t *options[128];
    size_t count = controller_select_options(select, options);
    if (count == SIZE_MAX) return 0;
    size_t match = SIZE_MAX;
    for (size_t at = 0; at < count; at++) {
        if (controller_select_option_key(options[at]) != choice) continue;
        if (match != SIZE_MAX || node_effectively_disabled(options[at])) return 0;
        match = at;
    }
    if (match == SIZE_MAX) return 0;
    char state[128], previous[128];
    bool changed = false;
    for (size_t at = 0; at < count; at++) {
        state[at] = at == match ? '1' : '0';
        changed |= document_option_selected(options[at]) != (at == match);
    }
    if (!changed) return 0;
    return controller_select_apply(options, count, state, previous) ? count : SIZE_MAX;
}

static ControllerNativeDefaultResult controller_advance_select(
    BrowserController *controller, lxb_dom_node_t *select)
{
    lxb_dom_node_t *options[128];
    size_t count = controller_select_options(select, options), selected = SIZE_MAX;
    if (count == SIZE_MAX) return CONTROLLER_NATIVE_DEFAULT_FAILED;
    if (count == 0) return CONTROLLER_NATIVE_DEFAULT_NONE;
    lxb_dom_node_t *current = document_selected_option(select);
    for (size_t at = 0; at < count; at++)
        if (options[at] == current) selected = at;
    size_t next = selected == SIZE_MAX ? count - 1 : selected;
    bool found = false;
    for (size_t checked = 0; checked < count; checked++) {
        next = (next + 1u) % count;
        if (!node_effectively_disabled(options[next])) {
            found = true;
            break;
        }
    }
    if (!found || next == selected) return CONTROLLER_NATIVE_DEFAULT_NONE;
    char previous[128], state[128];
    for (size_t at = 0; at < count; at++) state[at] = at == next ? '1' : '0';
    if (!controller_select_apply(options, count, state, previous))
        return CONTROLLER_NATIVE_DEFAULT_FAILED;
    if (controller_native_default_refresh(controller))
        return CONTROLLER_NATIVE_DEFAULT_CHANGED;
    controller_select_restore_markers(options, previous, count);
    (void) controller_native_default_refresh(controller);
    return CONTROLLER_NATIVE_DEFAULT_FAILED;
}

static bool controller_parse_number(const char *text, size_t length,
                                    double *value)
{
    if (text == NULL || value == NULL || length == 0 || length >= 64u)
        return false;
    char copy[64];
    memcpy(copy, text, length);
    copy[length] = '\0';
    char *end = NULL;
    double parsed = strtod(copy, &end);
    if (end == copy || *end != '\0' || parsed != parsed
        || parsed > 1.0e12 || parsed < -1.0e12) return false;
    *value = parsed;
    return true;
}

static bool controller_parse_number_attribute(lxb_dom_node_t *node,
                                              const char *name,
                                              double *value)
{
    size_t length = 0;
    const char *text = document_attribute(node, name, &length);
    return controller_parse_number(text, length, value);
}

static ControllerNativeDefaultResult controller_advance_range(
    BrowserController *controller, lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *text = document_control_value(node, &length);
    if (text == NULL)
        text = document_attribute(node, "value", &length);
    double minimum = 0.0, maximum = 100.0, step = 1.0;
    (void) controller_parse_number_attribute(node, "min", &minimum);
    (void) controller_parse_number_attribute(node, "max", &maximum);
    if (maximum < minimum) maximum = minimum;
    double value = minimum + (maximum - minimum) / 2.0;
    if (!controller_parse_number(text, length, &value)) {
        value = minimum + (maximum - minimum) / 2.0;
    } else if (value < minimum) value = minimum;
    else if (value > maximum) value = maximum;
    if (!controller_parse_number_attribute(node, "step", &step)
        || step <= 0.0) step = 1.0;
    double next = value + step;
    if (next > maximum) next = maximum;
    if (next == value) return CONTROLLER_NATIVE_DEFAULT_NONE;
    char output[64];
    int written = snprintf(output, sizeof(output), "%.9g", next);
    DocumentControlValueSnapshot state_snapshot = {0};
    if (written <= 0 || (size_t) written >= sizeof(output)
        || !document_control_value_snapshot(
               &controller->navigation->page.document, node,
               &state_snapshot)
        || !document_control_value_transaction_set(
               &controller->navigation->page.document, node, output,
               (size_t) written, &state_snapshot)) {
        return CONTROLLER_NATIVE_DEFAULT_FAILED;
    }
    if (controller_native_default_refresh(controller)) {
        document_control_value_commit(
            &controller->navigation->page.document, &state_snapshot);
        document_control_mark_user_edit(node);
        return CONTROLLER_NATIVE_DEFAULT_CHANGED;
    }
    (void) document_control_value_restore(
        &controller->navigation->page.document, node, &state_snapshot);
    (void) controller_native_default_refresh(controller);
    return CONTROLLER_NATIVE_DEFAULT_FAILED;
}

typedef enum {
    CONTROLLER_RESET_NONE = 0,
    CONTROLLER_RESET_CHECKED,
    CONTROLLER_RESET_VALUE,
    CONTROLLER_RESET_OPTION
} ControllerResetKind;

typedef struct {
    lxb_dom_node_t *node;
    ControllerResetKind kind;
    bool attribute_present;
    bool attribute_true;
    DocumentControlValueSnapshot value_state;
    DocumentControlCheckedSnapshot checked_state;
} ControllerResetSnapshot;

static void controller_reset_restore(
    BrowserController *controller, ControllerResetSnapshot *snapshots,
    size_t count)
{
    for (size_t at = 0; at < count; at++) {
        ControllerResetSnapshot *snapshot = &snapshots[at];
        if (snapshot->kind == CONTROLLER_RESET_CHECKED) {
            (void) document_control_checked_restore(
                &controller->navigation->page.document, snapshot->node,
                &snapshot->checked_state);
        } else if (snapshot->kind == CONTROLLER_RESET_VALUE) {
            if (snapshot->value_state.transaction_active) {
                (void) document_control_value_restore(
                    &controller->navigation->page.document, snapshot->node,
                    &snapshot->value_state);
            }
        } else if (snapshot->attribute_present) {
            (void) controller_attribute_set(
                snapshot->node, "data-tilefinch-option-selected",
                snapshot->attribute_true ? "true" : "false");
        } else {
            (void) controller_attribute_remove(
                snapshot->node, "data-tilefinch-option-selected");
        }
    }
}

static ControllerNativeDefaultResult controller_reset_form(
    BrowserController *controller, lxb_dom_node_t *form)
{
    /* Admission is a read-only pass. In particular, a form exceeding the
       bounded snapshot table must not leave defaults or control-state
       allocations behind merely because Reset was attempted. */
    size_t admitted_count = 0;
    size_t visited = 0;
    for (lxb_dom_node_t *at = form->first_child;
         at != NULL && visited++ < 65536u;) {
        bool admitted = document_element_name_is(at, "input")
            || document_element_name_is(at, "textarea")
            || (document_element_name_is(at, "option")
                && has_attribute(
                    at, "data-tilefinch-option-selected"));
        if (admitted && ++admitted_count > 128u)
            return CONTROLLER_NATIVE_DEFAULT_FAILED;
        if (document_element_name_is(at, "option")
            && has_attribute(at, "data-tilefinch-option-selected")) {
            size_t marker_length = 0;
            const char *marker = document_attribute(
                at, "data-tilefinch-option-selected", &marker_length);
            if (marker == NULL
                || !((marker_length == 4u
                      && memcmp(marker, "true", 4u) == 0)
                     || (marker_length == 5u
                         && memcmp(marker, "false", 5u) == 0))) {
                return CONTROLLER_NATIVE_DEFAULT_FAILED;
            }
        }
        if (at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != NULL && at != form && at->next == NULL)
            at = at->parent;
        if (at == NULL || at == form) break;
        at = at->next;
    }
    if (visited >= 65536u) return CONTROLLER_NATIVE_DEFAULT_FAILED;
    if (admitted_count == 0) return CONTROLLER_NATIVE_DEFAULT_NONE;
    ControllerResetSnapshot *snapshots = budget_calloc(
        controller->navigation->budget, admitted_count, sizeof(*snapshots));
    if (snapshots == NULL) return CONTROLLER_NATIVE_DEFAULT_FAILED;
    size_t snapshot_count = 0;
    visited = 0;
    for (lxb_dom_node_t *at = form->first_child;
         at != NULL && visited++ < 65536u;) {
        if (document_element_name_is(at, "input")) {
            ControllerResetSnapshot *snapshot =
                &snapshots[snapshot_count++];
            snapshot->node = at;
            if (attribute_is(at, "type", "checkbox")
                || attribute_is(at, "type", "radio")) {
                if (!document_control_checked_snapshot(
                        &controller->navigation->page.document, at,
                        &snapshot->checked_state)) goto failed;
                if (snapshot->checked_state.checked_state >= 0) {
                    snapshot->kind = CONTROLLER_RESET_CHECKED;
                }
            } else {
                if (!document_control_value_snapshot(
                        &controller->navigation->page.document, at,
                        &snapshot->value_state)) goto failed;
                if (snapshot->value_state.state_present
                    && snapshot->value_state.value_present) {
                    if (!snapshot->value_state.default_value_known)
                        goto failed;
                    snapshot->kind = CONTROLLER_RESET_VALUE;
                }
            }
        } else if (document_element_name_is(at, "textarea")) {
            ControllerResetSnapshot *snapshot =
                &snapshots[snapshot_count++];
            snapshot->node = at;
            if (!document_control_value_snapshot(
                    &controller->navigation->page.document, at,
                    &snapshot->value_state)) goto failed;
            if (snapshot->value_state.state_present
                && snapshot->value_state.value_present) {
                if (!snapshot->value_state.default_value_known) goto failed;
                snapshot->kind = CONTROLLER_RESET_VALUE;
            }
        } else if (document_element_name_is(at, "option")
                   && has_attribute(
                          at, "data-tilefinch-option-selected")) {
            ControllerResetSnapshot *snapshot =
                &snapshots[snapshot_count++];
            snapshot->node = at;
            snapshot->kind = CONTROLLER_RESET_OPTION;
            snapshot->attribute_present = true;
            size_t marker_length = 0;
            const char *marker = document_attribute(
                at, "data-tilefinch-option-selected", &marker_length);
            snapshot->attribute_true = marker != NULL && marker_length == 4u
                && memcmp(marker, "true", 4u) == 0;
        }
        if (at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != NULL && at != form && at->next == NULL)
            at = at->parent;
        if (at == NULL || at == form) break;
        at = at->next;
    }
    if (visited >= 65536u || snapshot_count != admitted_count) goto failed;
    bool changed = false;
    for (size_t at = 0; at < snapshot_count; at++) {
        ControllerResetSnapshot *snapshot = &snapshots[at];
        if (snapshot->kind == CONTROLLER_RESET_CHECKED) {
            bool previous = document_control_checked(snapshot->node);
            if (!document_control_checked_set(
                    &controller->navigation->page.document, snapshot->node, -1))
                goto rollback;
            changed |= document_control_checked(snapshot->node) != previous;
        } else if (snapshot->kind == CONTROLLER_RESET_VALUE) {
            size_t length = 0;
            const char *value = NULL;
            if (!document_control_default_value(
                    &controller->navigation->page.document, snapshot->node,
                    &value, &length)) goto rollback;
            if (document_control_value_changed(snapshot->node)) {
                if (!document_control_value_transaction_set(
                        &controller->navigation->page.document,
                        snapshot->node, value, length,
                        &snapshot->value_state)) goto rollback;
                changed = true;
            }
        } else if (snapshot->kind == CONTROLLER_RESET_OPTION) {
            if (!controller_attribute_remove(
                    snapshot->node,
                    "data-tilefinch-option-selected")) goto rollback;
            changed = true;
        }
    }
    if (!changed) {
        for (size_t at = 0; at < snapshot_count; at++) {
            if (snapshots[at].value_state.transaction_active) {
                document_control_value_commit(
                    &controller->navigation->page.document,
                    &snapshots[at].value_state);
            }
        }
        budget_free(controller->navigation->budget, snapshots);
        return CONTROLLER_NATIVE_DEFAULT_NONE;
    }
    document_style_changed();
    if (!controller_native_default_refresh(controller)) goto rollback;
    for (size_t at = 0; at < snapshot_count; at++) {
        if (snapshots[at].value_state.transaction_active) {
            document_control_value_commit(
                &controller->navigation->page.document,
                &snapshots[at].value_state);
        }
    }
    budget_free(controller->navigation->budget, snapshots);
    return CONTROLLER_NATIVE_DEFAULT_CHANGED;

rollback:
    controller_reset_restore(controller, snapshots, snapshot_count);
    document_style_changed();
    (void) controller_native_default_refresh(controller);
failed:
    budget_free(controller->navigation->budget, snapshots);
    return CONTROLLER_NATIVE_DEFAULT_FAILED;
}

static lxb_dom_node_t *controller_label_control(
    BrowserController *controller, lxb_dom_node_t *label)
{
    size_t for_length = 0;
    const char *for_value = document_attribute(label, "for", &for_length);
    lxb_dom_node_t *root = for_value != NULL && for_length != 0
        ? lxb_dom_interface_node(controller->navigation->page.document.html)
        : label;
    size_t visited = 0;
    for (lxb_dom_node_t *at = root;
         at != NULL && visited++ < 65536u;
         at = controller_next_node(at, root, false)) {
        if (for_value != NULL && for_length != 0) {
            size_t id_length = 0;
            const char *id = document_attribute(at, "id", &id_length);
            if (id == NULL || id_length != for_length
                || memcmp(id, for_value, for_length) != 0) continue;
        } else if (at == label) {
            continue;
        }
        if (document_element_name_is(at, "input") || document_element_name_is(at, "button")
            || document_element_name_is(at, "select") || document_element_name_is(at, "textarea")) {
            return at;
        }
        if (for_value != NULL && for_length != 0) return NULL;
    }
    return NULL;
}

static ControllerNativeDefaultResult controller_native_default(
    BrowserController *controller, lxb_dom_node_t *node, unsigned depth)
{
    if (controller == NULL || node == NULL || depth > 1u
        || node_effectively_disabled(node)) return CONTROLLER_NATIVE_DEFAULT_NONE;
    ControllerNativeDefaultResult result = CONTROLLER_NATIVE_DEFAULT_NONE;
    if (document_element_name_is(node, "input")
        && (attribute_is(node, "type", "checkbox")
            || attribute_is(node, "type", "radio"))) {
        result = controller_toggle_choice(controller, node);
    } else if (document_element_name_is(node, "input")
               && attribute_is(node, "type", "range")) {
        result = controller_advance_range(controller, node);
    } else if (document_element_name_is(node, "select")) {
        result = controller_advance_select(controller, node);
    } else if ((document_element_name_is(node, "input")
                || document_element_name_is(node, "button"))
               && attribute_is(node, "type", "reset")) {
        lxb_dom_node_t *form = form_owner(node);
        result = form == NULL ? CONTROLLER_NATIVE_DEFAULT_NONE
                              : controller_reset_form(controller, form);
    } else if (document_element_name_is(node, "summary")
               && node->parent != NULL
               && document_element_name_is(node->parent, "details")) {
        lxb_dom_node_t *first_summary = NULL;
        for (lxb_dom_node_t *child = node->parent->first_child;
             child != NULL; child = child->next) {
            if (document_element_name_is(child, "summary")) {
                first_summary = child;
                break;
            }
        }
        if (first_summary == node) {
            bool open = has_attribute(node->parent, "open");
            bool changed = open
                ? controller_attribute_remove(node->parent, "open")
                : controller_attribute_set(node->parent, "open", "");
            if (!changed) return CONTROLLER_NATIVE_DEFAULT_FAILED;
            if (controller_native_default_refresh_changed(controller, node->parent))
                return CONTROLLER_NATIVE_DEFAULT_CHANGED;
            (void) (open
                ? controller_attribute_set(node->parent, "open", "")
                : controller_attribute_remove(node->parent, "open"));
            (void) controller_native_default_refresh_changed(controller, node->parent);
            return CONTROLLER_NATIVE_DEFAULT_FAILED;
        }
    } else if (document_element_name_is(node, "label")) {
        lxb_dom_node_t *control = controller_label_control(controller, node);
        result = control == NULL ? CONTROLLER_NATIVE_DEFAULT_NONE
            : controller_native_default(controller, control, depth + 1u);
    }
    return result;
}

static bool controller_javascript_reference(const char *value, size_t length)
{
    static const char scheme[] = "javascript:";
    while (length != 0 && isspace((unsigned char) *value)) {
        value++;
        length--;
    }
    return length >= sizeof(scheme) - 1u
        && strncasecmp(value, scheme, sizeof(scheme) - 1u) == 0;
}

bool controller_focus_node(BrowserController *controller,
                           lxb_dom_node_t *node)
{
    if (controller == NULL || controller->navigation == NULL
        || node == NULL) return false;
    if (!resolve_focus_node(controller, node)) return false;
    controller->focus_moves++;
    return synchronize_dom_focus(controller, node)
           && controller_reveal_focus(controller);
}

lxb_dom_node_t *controller_focused_node(
    const BrowserController *controller)
{
    if (controller == NULL
        || (controller->focus_kind != CONTROLLER_FOCUS_LINK
            && controller->focus_kind != CONTROLLER_FOCUS_CONTROL)) {
        return NULL;
    }
    return retained_focus_node(controller);
}

bool controller_is_file_input(lxb_dom_node_t *node)
{
    return node && document_element_name_is(node, "input") &&
        attribute_is(node, "type", "file") && !node_effectively_disabled(node);
}

long controller_file_target(const BrowserController *controller)
{
    lxb_dom_node_t *node = controller_focused_node(controller);
    if (!controller_is_file_input(node)) return 0;
    ScriptRuntime *runtime = controller->navigation->page.runtime;
    return runtime ? script_runtime_node_weak_handle(runtime, node) : 0;
}

bool controller_restore_focus_node(BrowserController *controller,
                                   lxb_dom_node_t *node)
{
    if (controller == NULL || controller->navigation == NULL
        || node == NULL || !resolve_focus_node(controller, node)) {
        return false;
    }
    controller_refresh_authored_focus_outline(controller, node);
    return true;
}

bool controller_rebind_focus(BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    if (controller->focus_kind == CONTROLLER_FOCUS_NONE
        || controller->focus_kind == CONTROLLER_FOCUS_POINTER) return true;
    lxb_dom_node_t *node = retained_focus_node(controller);
    if (!resolve_focus_node(controller, node)) return false;
    controller_refresh_authored_focus_outline(
        controller, retained_focus_node(controller));
    return true;
}

bool controller_focused_link_region(
    const BrowserController *controller, const LinkRegion **link)
{
    if (link != NULL) *link = NULL;
    if (controller == NULL || controller->navigation == NULL
        || link == NULL) return false;
    bool control = false;
    size_t index = 0;
    if (!current_focus_region(controller, &control, &index) || control) {
        return false;
    }
    const LayoutDocument *layout = &controller->navigation->page.layout;
    if (index >= layout->link_count) return false;
    *link = &layout->links[index];
    return true;
}

/* The focused element's rect where the reader sees it, and the shift
   (scroll containers plus any viewport-fixed pinning) from its laid-out
   geometry to there. */
static bool focused_rect_shifted(const BrowserController *controller,
                                 int *x, int *y, int *width, int *height,
                                 int *shift_x, int *shift_y)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    int rx, ry, rw, rh;
    int sx = 0, sy = 0;
    bool control_focus = false;
    size_t region_index = 0;
    bool region = current_focus_region(
        controller, &control_focus, &region_index);
    if (region) {
        if (!focus_region_rect(
                controller, NULL, control_focus, region_index, false,
                               &rx, &ry, &rw, &rh)) return false;
        const LayoutDocument *layout =
            &controller->navigation->page.layout;
        if (control_focus) {
            sx = rx - layout->controls[region_index].x;
            sy = ry - layout->controls[region_index].y;
        } else {
            sx = rx - layout->links[region_index].x;
            sy = ry - layout->links[region_index].y;
        }
        if (control_focus) {
            const ControlRegion *control = &layout->controls[region_index];
            const LayoutNodeBox *box = layout_box_for_node(
                layout, retained_focus_node(controller));
            /*
             * ControlRegion is deliberately at least 30 CSS pixels tall so
             * small authored controls remain comfortable pointer targets.
             * That accessibility expansion is not part of the element's
             * painted border box, however.  Using it for an authored
             * :focus outline made compact game menus look as though their
             * buttons had oversized custom chrome.  Preserve the generous
             * hit target while painting and exposing focus geometry from the
             * visual box.  Fixed and scrolled controls carry a delta from
             * focus_region_rect(), which must follow the replacement box.
             */
            if (control->type != CONTROL_RESIZE && box != NULL
                && box->width > 0 && box->height > 0) {
                rx = controller_add_coordinate(box->x, sx);
                ry = controller_add_coordinate(box->y, sy);
                rw = box->width;
                rh = box->height;
            }
        } else {
            lxb_dom_node_t *node = retained_focus_node(controller);
            const LayoutNodeBox *box = layout_box_for_node(layout, node);
            /*
             * A block anchor contributes one authoritative border-box link
             * region as well as regions for its positioned/decorative
             * descendants. Unioning those fragments can pull the device
             * focus ring toward an overlaid play glyph even though the link's
             * visible silhouette is its border box. Prefer the exact retained
             * box region when it exists; ordinary multi-line inline anchors
             * have no such region and retain the fragment union below.
             */
            size_t block_box_index = SIZE_MAX;
            for (size_t i = 0; box != NULL && i < layout->link_count; i++) {
                const LinkRegion *link = &layout->links[i];
                if (link->node != node || link->x != box->x
                    || link->y != box->y || link->width != box->width
                    || link->height != box->height) continue;
                block_box_index = i;
                break;
            }
            bool block_box_region = block_box_index != SIZE_MAX;
            if (block_box_region) {
                const LinkRegion *link = &layout->links[block_box_index];
                bool contains_fragments = true;
                for (size_t fragment = 0;
                     fragment < layout->link_count; fragment++) {
                    const LinkRegion *part = &layout->links[fragment];
                    if (part->node != node) continue;
                    if (part->x < link->x || part->y < link->y
                        || part->x + part->width > link->x + link->width
                        || part->y + part->height
                               > link->y + link->height) {
                        contains_fragments = false;
                        break;
                    }
                }
                block_box_region = contains_fragments;
                if (block_box_region) {
                    if (!focus_region_rect(
                            controller, NULL, false, block_box_index, false,
                            &rx, &ry, &rw, &rh)) return false;
                    sx = rx - link->x;
                    sy = ry - link->y;
                }
            }
            if (block_box_region) goto resolved;
            int right = rx + rw, bottom = ry + rh;
            for (size_t i = 0; node != NULL && i < layout->link_count; i++) {
                const LinkRegion *link = &layout->links[i];
                if (link->node != node) continue;
                int part_x = link->x + sx;
                int part_y = link->y + sy;
                if (part_x < rx) rx = part_x;
                if (part_y < ry) ry = part_y;
                if (part_x + link->width > right)
                    right = part_x + link->width;
                if (part_y + link->height > bottom)
                    bottom = part_y + link->height;
            }
            rw = right - rx;
            rh = bottom - ry;
        }
    } else if (controller->focus_kind == CONTROLLER_FOCUS_POINTER
               && controller->pointer_node != NULL) {
        LayoutScrollPlacement placement;
        if (layout_node_scroll_placement(
                &controller->navigation->page.layout, NULL,
                controller->pointer_node, &placement)) {
            sx = placement.dx;
            sy = placement.dy;
        }
        rx = controller_add_coordinate(controller->pointer_x, sx);
        ry = controller_add_coordinate(controller->pointer_y, sy);
        rw = controller->pointer_width; rh = controller->pointer_height;
    } else {
        return false;
    }
resolved:
    if (x != NULL) *x = rx;
    if (y != NULL) *y = ry;
    if (width != NULL) *width = rw;
    if (height != NULL) *height = rh;
    if (shift_x != NULL) *shift_x = sx;
    if (shift_y != NULL) *shift_y = sy;
    return true;
}

bool controller_focused_rect(const BrowserController *controller,
                             int *x, int *y, int *width, int *height)
{
    return focused_rect_shifted(controller, x, y, width, height,
                                NULL, NULL);
}

bool controller_focused_clip(const BrowserController *controller,
                             int *left, int *top, int *right, int *bottom,
                             bool *clipped_x, bool *clipped_y)
{
    if (left == NULL || top == NULL || right == NULL || bottom == NULL
        || clipped_x == NULL || clipped_y == NULL) return false;
    *clipped_x = *clipped_y = false;
    int shift_x = 0, shift_y = 0;
    if (!focused_rect_shifted(controller, NULL, NULL, NULL, NULL,
                              &shift_x, &shift_y)) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    LayoutScrollPlacement placement;
    if (!layout_node_overflow_placement(
            layout, controller_focused_node(controller), &placement))
        return true;
    /* The clips sit in the scrolled document space the focus geometry
       reaches before any viewport-fixed pinning; pin them alike. */
    int pin_x = shift_x - placement.dx, pin_y = shift_y - placement.dy;
    *clipped_x = placement.clipped_x;
    *clipped_y = placement.clipped_y;
    *left = controller_add_coordinate(placement.clip_left, pin_x);
    *right = controller_add_coordinate(placement.clip_right, pin_x);
    *top = controller_add_coordinate(placement.clip_top, pin_y);
    *bottom = controller_add_coordinate(placement.clip_bottom, pin_y);
    return true;
}

bool controller_focused_outline_style(
    BrowserController *controller, ControllerFocusOutline *outline)
{
    if (controller == NULL || controller->navigation == NULL
        || outline == NULL) return false;
    if (controller->authored_focus_stylesheet_generation
            != controller->navigation->page.stylesheet.build_generation
        || controller->authored_focus_relayout_generation
            != controller->navigation->incremental_relayouts) {
        controller_refresh_authored_focus_outline(
            controller, retained_focus_node(controller));
    }
    if (!controller->has_authored_focus_outline) return false;
    *outline = controller->authored_focus_outline;
    return true;
}

bool controller_focused_link_url(const BrowserController *controller,
                                 char *url, size_t capacity)
{
    return controller && controller->focus_kind == CONTROLLER_FOCUS_LINK
        && controller_link_url_at(controller, controller->focus_index, url, capacity);
}

bool controller_link_url_at(const BrowserController *controller, size_t index,
                            char *url, size_t capacity)
{
    if (!controller || !controller->navigation
        || index >= controller->navigation->page.layout.link_count) return false;
    NavigationSession *navigation = controller->navigation;
    const NavigationEntry *entry = navigation_current(navigation);
    const char *base = navigation->page.resource_base_url[0]
        ? navigation->page.resource_base_url : (entry == NULL ? NULL : entry->url);
    const LinkRegion *link = &navigation->page.layout.links[index];
    return base != NULL && fetch_resolve_url(base, link->url, url, capacity);
}

bool controller_focused_download_url(BrowserController *controller,
                                     char *url, size_t capacity)
{
    return controller_focused_link_url(controller, url, capacity)
        && file_download_url_supported(url);
}

/* A press that left the page as it was because its behaviour is in page
   scripts that stopped. NATIVE_NOTHING says the browser's own default for
   NODE changed nothing either. A label is left out: its native default is
   focusing its control, which is not a script's job. */
static void controller_note_stopped_scripts(
    const BrowserController *controller, lxb_dom_node_t *node,
    bool native_nothing, ControllerAction *action)
{
    const NavigationSession *navigation = controller->navigation;
    action->page_scripts_stopped = native_nothing
        && action->type == CONTROLLER_ACTION_CONTROL
        && action->activation_outcome
               == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
        && navigation->page.runtime == NULL
        && navigation->page.script_stop.reason != NAVIGATION_SCRIPT_STOP_NONE
        && !document_element_name_is(node, "label");
}

/* Enter in FIELD, in browser order: keydown and keypress on the field, the
   implicit submission they default to (HTML; a field outside a form has
   none), then keyup (controller_activate). A cancelled keydown or keypress
   submits nothing. */
static bool controller_enter_in_field(BrowserController *controller,
                                      lxb_dom_node_t *field,
                                      ControllerAction *action)
{
    long handle = controller_node_snapshot_handle(controller, field);
    if (controller->navigation->page.runtime != NULL && handle == 0)
        return false;
    ControllerActivationOutcome key = controller_enter_down(controller, field);
    lxb_dom_node_t *live = controller_node_snapshot_resolve(
        controller, handle, field);
    memset(action, 0, sizeof(*action));
    action->activation_outcome = key;
    if (key == CONTROLLER_ACTIVATION_CANCELLED
        || key == CONTROLLER_ACTIVATION_RUNTIME_FAILED || live == NULL) {
        action->type = CONTROLLER_ACTION_NONE;
        return true;
    }
    if (form_owner(live) == NULL) {
        action->type = CONTROLLER_ACTION_CONTROL;
        return true;
    }
    return controller_build_implicit_form_action(
        controller, live, CONTROLLER_ACTIVATION_NOT_DISPATCHED, action);
}

static bool controller_activate_press(BrowserController *controller,
                                      ControllerAction *action);

/* X (or Enter) on the focus. An Enter keydown it delivered gets its keyup
   once the press's defaults have run. */
bool controller_activate(BrowserController *controller,
                         ControllerAction *action)
{
    if (controller == NULL || controller->navigation == NULL
        || action == NULL) return false;
    controller->enter_release_pending = false;
    bool activated = controller_activate_press(controller, action);
    controller_enter_up(controller);
    return activated;
}

static bool controller_activate_press(BrowserController *controller,
                                      ControllerAction *action)
{
    if (controller == NULL || controller->navigation == NULL
        || action == NULL) return false;
    memset(action, 0, sizeof(*action));
    NavigationSession *navigation = controller->navigation;
    if (controller->focus_kind != CONTROLLER_FOCUS_NONE
        && !resolve_focus_node(controller, retained_focus_node(controller))) {
        controller->pointer_click_pending = false;
        return false;
    }
    const LayoutDocument *layout = &navigation->page.layout;
    if (controller->focus_kind == CONTROLLER_FOCUS_LINK
        && controller->focus_index < layout->link_count) {
        const LinkRegion *link = &layout->links[controller->focus_index];
        const NavigationEntry *current = navigation_current(navigation);
        lxb_dom_node_t *node = link->node;
        /* An engine shortcut is local even if the author's <base> points
           to a different page or origin. Authored links still use <base>. */
        bool native_skip = has_attribute(node, READER_BASIC_SKIP_MARKER)
            && controller_node_in_native_basic_root(controller, node);
        const char *resolution_base = !native_skip
            && navigation->page.resource_base_url[0] != '\0'
            ? navigation->page.resource_base_url
            : (current == NULL ? NULL : current->url);
        /* An over-limit URL cannot be represented as a navigation target;
           copying a prefix would follow a different address. The click
           still reaches page handlers below. */
        bool oversized = link->url_length >= sizeof(action->url);
        bool resolved = !oversized && current != NULL
            && fetch_resolve_url(resolution_base, link->url, action->url,
                                 sizeof(action->url));
        if (native_skip && !resolved) return false;
        if (!resolved && !oversized) {
            size_t length = link->url_length;
            if (length >= sizeof(action->url)) length = sizeof(action->url) - 1;
            memcpy(action->url, link->url, length);
            action->url[length] = '\0';
        }
        bool javascript_reference = controller_javascript_reference(
            link->url, link->url_length);
        action->type = javascript_reference
            ? CONTROLLER_ACTION_CONTROL : CONTROLLER_ACTION_NAVIGATE;
        if (javascript_reference) action->url[0] = '\0';
        else if (oversized) action->type = CONTROLLER_ACTION_NONE;
        action->prefer_native_media = has_attribute(
            node, "data-tilefinch-provider-media");
        if (navigation->page.document.feed_view && navigation->page.feed_next
            && has_attribute(node, "data-feed-more")) {
            action->feed_more = navigation->page.feed_next;
            snprintf(action->url, sizeof(action->url), "%s", navigation->page.document_url);
        }
        action->prefer_download = !action->feed_more && !native_skip && !javascript_reference
            && (file_download_url_candidate(action->url)
                || (current != NULL && has_attribute(node, "download")
                    && file_download_url_supported(action->url)
                    && tilefinch_url_same_origin(current->url, action->url)));
        controller->activations++;
        action->activation_outcome =
            controller_dispatch_activation(controller, node, true);
        if (action->activation_outcome == CONTROLLER_ACTIVATION_CANCELLED) {
            action->type = CONTROLLER_ACTION_NONE;
            action->url[0] = '\0';
        } else if (action->activation_outcome
                       == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
            action->type = CONTROLLER_ACTION_NONE;
            action->url[0] = '\0';
        } else if (action->type == CONTROLLER_ACTION_NAVIGATE) {
            script_runtime_note_link_default(navigation->page.runtime);
        } else if (javascript_reference) {
            controller_note_stopped_scripts(controller, node, true, action);
        }
        /* javascript: URLs are executable navigation defaults, not request
           targets. Tilefinch has no policy-admitted JavaScript-URL evaluator;
           in particular javascript:void(0) is therefore a safe inert
           control after its ordinary click handler runs, never a fetch. */
        return true;
    }
    if (controller->focus_kind == CONTROLLER_FOCUS_CONTROL
        && controller->focus_index < layout->control_count) {
        lxb_dom_node_t *node = layout->controls[controller->focus_index].node;
        /* Engine-marked recovery controls are browser chrome embedded in the
           page flow, not author controls. Dispatching their activation into
           a degraded realm would let the failed page cancel or remove the
           only recovery surface before the native action is built. */
        if (controller_is_declared_media_card(controller, node)) {
            controller->activations++;
            return controller_build_document_media_action(
                controller, action);
        }
        /* Enter in a text field (START, or the keyboard's Done on a form's
           only field) is implicit submission, not another click on the
           input. Pointer entry already dispatched its click; only the
           form's default submitter receives a synthetic click. X reaches
           here only on a readonly field, which the PSP cannot type into: in
           a form it submits as Enter does, and outside one it stays a
           press that clicks (a readonly field that opens a picker). */
        if (input_blocks_implicit_submission(node)
            && (form_owner(node) != NULL
                || !has_attribute(node, "readonly"))) {
            controller->pointer_click_pending = false;
            controller->activations++;
            return controller_enter_in_field(controller, node, action);
        }
        ControllerChoiceSnapshot choice_snapshots[128];
        size_t choice_snapshot_count = 0;
        if (!controller_choice_snapshot(
                controller, node, choice_snapshots,
                &choice_snapshot_count)) return false;
        long activation_handle = controller_node_snapshot_handle(
            controller, node);
        if (navigation->page.runtime != NULL && activation_handle == 0)
            return false;
        size_t handlers_before = navigation->page.script_result
            .event_handlers_invoked;
        action->type = CONTROLLER_ACTION_CONTROL;
        controller->activations++;
        /* A focused media element is Play on that element: the page still
           sees the click, but the native player opens its media whether the
           page's handler cancels it or fails (a page player whose own
           play() has nothing the PSP can open would otherwise leave Cross
           doing nothing). */
        bool media_element = document_element_name_is(node, "video")
            || document_element_name_is(node, "audio");
        action->activation_outcome =
            controller_dispatch_activation(controller, node, true);
        if (action->activation_outcome == CONTROLLER_ACTIVATION_CANCELLED
            && !media_element) {
            action->type = CONTROLLER_ACTION_NONE;
            return true;
        }
        node = controller_node_snapshot_resolve(
            controller, activation_handle, node);
        if (node == NULL) {
            if (action->activation_outcome
                    == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
                controller_choice_restore(
                    controller, choice_snapshots, choice_snapshot_count);
            }
            action->type = CONTROLLER_ACTION_NONE;
            return true;
        }
        if (media_element
            && (document_element_name_is(node, "video") || document_element_name_is(node, "audio")))
            return controller_build_media_action(controller, node, action);
        bool native_nothing = false;
        if (action->activation_outcome
                == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
            || action->activation_outcome
                == CONTROLLER_ACTIVATION_RUNTIME_REFUSED) {
            ControllerNativeDefaultResult default_result =
                controller_native_default(controller, node, 0);
            if (default_result == CONTROLLER_NATIVE_DEFAULT_FAILED)
                return false;
            native_nothing = default_result == CONTROLLER_NATIVE_DEFAULT_NONE;
        }
        if (action->activation_outcome
                == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
            controller_choice_restore(
                controller, choice_snapshots, choice_snapshot_count);
            action->type = CONTROLLER_ACTION_NONE;
            return true;
        }
        if (document_element_name_is(node, "video") || document_element_name_is(node, "audio")) {
            return controller_build_media_action(
                controller, node, action);
        }
        bool submit = node_is_submit_button(node);
        lxb_dom_node_t *form = submit ? form_owner(node) : NULL;
        if (form != NULL) {
            return controller_build_form_action_with_outcome(
                controller, form, node, true,
                action->activation_outcome, action);
        }
        (void) controller_try_structured_audio_fallback(
            controller, node, handlers_before, action);
        controller_note_stopped_scripts(controller, node, native_nothing, action);
        return true;
    }
    if (controller->focus_kind == CONTROLLER_FOCUS_POINTER
        && retained_focus_node(controller) != NULL) {
        lxb_dom_node_t *node = retained_focus_node(controller);
        if (controller_is_declared_media_card(controller, node)) {
            controller->activations++;
            return controller_build_document_media_action(
                controller, action);
        }
        ControllerChoiceSnapshot choice_snapshots[128];
        size_t choice_snapshot_count = 0;
        if (!controller_choice_snapshot(
                controller, node, choice_snapshots,
                &choice_snapshot_count)) return false;
        long activation_handle = controller_node_snapshot_handle(
            controller, node);
        if (navigation->page.runtime != NULL && activation_handle == 0)
            return false;
        size_t handlers_before = navigation->page.script_result
            .event_handlers_invoked;
        action->type = CONTROLLER_ACTION_CONTROL;
        controller->activations++;
        bool native_nothing = false;
        action->activation_outcome =
            controller_dispatch_activation(controller, node, true);
        if (action->activation_outcome == CONTROLLER_ACTIVATION_CANCELLED) {
            action->type = CONTROLLER_ACTION_NONE;
        } else {
            node = controller_node_snapshot_resolve(
                controller, activation_handle, node);
            if (node == NULL) {
                if (action->activation_outcome
                        == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
                    controller_choice_restore(
                        controller, choice_snapshots,
                        choice_snapshot_count);
                }
                action->type = CONTROLLER_ACTION_NONE;
                return true;
            }
            if (action->activation_outcome
                    == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
                || action->activation_outcome
                    == CONTROLLER_ACTIVATION_RUNTIME_REFUSED) {
                ControllerNativeDefaultResult default_result =
                    controller_native_default(controller, node, 0);
                if (default_result == CONTROLLER_NATIVE_DEFAULT_FAILED)
                    return false;
                native_nothing =
                    default_result == CONTROLLER_NATIVE_DEFAULT_NONE;
            }
            if (action->activation_outcome
                    == CONTROLLER_ACTIVATION_RUNTIME_FAILED) {
                controller_choice_restore(
                    controller, choice_snapshots, choice_snapshot_count);
                action->type = CONTROLLER_ACTION_NONE;
                return true;
            }
        }
        if (action->type == CONTROLLER_ACTION_NONE) {
            return true;
        } else if (document_element_name_is(node, "video")
                   || document_element_name_is(node, "audio")) {
            return controller_build_media_action(
                controller, node, action);
        } else {
            /* A painted descendant of a control without a ControlRegion
               still activates that control. The click above targets the
               descendant; only its uncancelled default walks to the button. */
            lxb_dom_node_t *at = node;
            for (unsigned depth = 0; at != NULL && depth < 256;
                 depth++, at = at->parent) {
                if (node_is_submit_button(at)) {
                    lxb_dom_node_t *form = node_effectively_disabled(at)
                        ? NULL : form_owner(at);
                    if (form != NULL) {
                        return controller_build_form_action_with_outcome(
                            controller, form, at, true,
                            action->activation_outcome, action);
                    }
                    break;
                }
                if (document_element_name_is(at, "button")
                    || document_element_name_is(at, "form")
                    || document_node_is_shadow_carrier(at)) break;
            }
            (void) controller_try_structured_audio_fallback(
                controller, node, handlers_before, action);
            controller_note_stopped_scripts(
                controller, node, native_nothing, action);
        }
        return true;
    }
    return false;
}

/* An edit whose beforeinput ran but whose change did not happen: the page
   still sees the keyboard's composition end and key release. */
static void controller_abort_edit_events(BrowserController *controller)
{
    NavigationSession *navigation = controller->navigation;
    if (navigation->page.runtime == NULL || !navigation->page.loaded
        || navigation->page.document.html == NULL) return;
    (void) navigation_dispatch_node_input_event(
        navigation, lxb_dom_interface_node(navigation->page.document.html),
        "inputabort", NULL, "", NULL);
}

/* A keyboard replacement describes the whole plain text. Only change a
   single text run when the unchanged prefix and suffix prove the target.
   Never flatten paragraphs, inline formatting or embedded controls. */
static lxb_dom_node_t *editable_run(lxb_dom_node_t *root,
                                    const char **value, size_t *length)
{
    if (!root->first_child) return root;
    size_t visited = 0, total = 0, start = 0;
    lxb_dom_node_t *target = NULL;
    char old[CONTROLLER_EDIT_LIMIT + 1];
    bool prefix = true;
    for (lxb_dom_node_t *at = root->first_child; at; at = form_tree_next(at, root, false)) {
        if (++visited > CONTROLLER_FORM_NODE_LIMIT) return NULL;
        if (at->type != LXB_DOM_NODE_TYPE_TEXT) continue;
        lexbor_str_t text = lxb_dom_interface_character_data(at)->data;
        if (text.length > CONTROLLER_EDIT_LIMIT - total) return NULL;
        if (text.length) memcpy(old + total, text.data, text.length);
        if (prefix) {
            start = total;
            target = at;
            prefix = text.length <= *length - total &&
                !memcmp(old + total, *value + total, text.length);
        }
        total += text.length;
    }
    if (!target) {
        /* Empty editors often contain a paragraph with a placeholder
           break. Insert before it rather than replacing the paragraph. */
        target = root;
        while (target->first_child) {
            lxb_dom_node_t *child = target->first_child;
            if (child->next || attribute_is(child, "contenteditable", "false")) return NULL;
            if (document_node_is_tag(child, LXB_TAG_BR)) return child;
            if (!document_node_is_tag(child, LXB_TAG_P)
                && !document_node_is_tag(child, LXB_TAG_DIV)
                && !document_node_is_tag(child, LXB_TAG_SPAN)) return NULL;
            target = child;
        }
        return target;
    }
    size_t tail = total - start - lxb_dom_interface_character_data(target)->data.length;
    if (tail > *length - start || memcmp(old + total - tail, *value + *length - tail, tail))
        return NULL;
    for (lxb_dom_node_t *at = target->parent; at != root; at = at->parent)
        if (attribute_is(at, "contenteditable", "false")
            || document_element_name_is(at, "script") || document_element_name_is(at, "style"))
            return NULL;
    *value += start;
    *length -= start + tail;
    return target;
}

static bool set_control_value(BrowserController *controller,
                              const char *value, size_t length,
                              const char *data, const char *input_type)
{
    NavigationSession *navigation = controller->navigation;
    LayoutDocument *layout = &navigation->page.layout;
    if (!resolve_focus_node(controller, retained_focus_node(controller))) {
        return false;
    }
    if (controller->focus_kind != CONTROLLER_FOCUS_CONTROL
        || controller->focus_index >= layout->control_count) return false;
    ControlRegion control = layout->controls[controller->focus_index];
    if (control.type != CONTROL_INPUT && control.type != CONTROL_TEXTAREA
        && control.type != CONTROL_EDITABLE) {
        return false;
    }
    /* Readonly is part of the native mutation boundary, not merely an OSK
       presentation hint. This also protects callers that invoke replacement
       directly without first consulting controller_text_input_info(). */
    if ((control.type == CONTROL_INPUT
         || control.type == CONTROL_TEXTAREA)
        && has_attribute(control.node, "readonly")) return false;
    bool native_basic = controller_node_in_native_basic_root(
        controller, control.node);
    long control_handle = 0;
    if (navigation->page.runtime != NULL && !native_basic) {
        control_handle = controller_node_snapshot_handle(
            controller, control.node);
        if (control_handle == 0) return false;
        if (!navigation_dispatch_node_input_event(
                navigation, control.node, "beforeinput", data, input_type,
                NULL)) {
            return false;
        }
        if (navigation->page.script_result.last_event_cancelled) return true;
        control.node = controller_node_snapshot_resolve(
            controller, control_handle, control.node);
        /* Author code may remove the edited control (or retire the realm)
           from beforeinput. The input was delivered, but there is no longer
           a connected native target on which to replay the default. */
        if (control.node == NULL) {
            controller_abort_edit_events(controller);
            return true;
        }
    }
    const char *run = value;
    size_t run_length = length;
    lxb_dom_node_t *target = control.type == CONTROL_EDITABLE
        ? editable_run(control.node, &run, &run_length) : control.node;
    if (!target || node_effectively_disabled(control.node)
        || (control.type != CONTROL_EDITABLE && has_attribute(control.node, "readonly"))) {
        if (control_handle != 0) controller_abort_edit_events(controller);
        return false;
    }
    bool retained_value = control.type == CONTROL_INPUT
        || control.type == CONTROL_TEXTAREA;
    DocumentControlValueSnapshot value_snapshot = {0};
    if (retained_value
        && !document_control_value_snapshot(
               &navigation->page.document, control.node, &value_snapshot)) {
        if (control_handle != 0) controller_abort_edit_events(controller);
        return false;
    }
    BudgetAllocationOwner previous_owner =
        document_allocation_owner_enter(&navigation->page.document);
    lxb_status_t status = LXB_STATUS_OK;
    if (retained_value) {
        status = document_control_value_transaction_set(
            &navigation->page.document, control.node, value, length,
            &value_snapshot)
            ? LXB_STATUS_OK : LXB_STATUS_ERROR;
    } else if (document_node_is_tag(target, LXB_TAG_BR)) {
        lxb_dom_text_t *text = lxb_dom_document_create_text_node(
            target->owner_document, (const lxb_char_t *)run, run_length);
        if (text) lxb_dom_node_insert_before(target, lxb_dom_interface_node(text));
        else status = LXB_STATUS_ERROR_MEMORY_ALLOCATION;
    } else if (control.type == CONTROL_EDITABLE) {
        status = lxb_dom_node_text_content_set(
            target, (const lxb_char_t *) run, run_length);
    }
    bool refreshed = status == LXB_STATUS_OK
        && document_refresh(&navigation->page.document);
    document_allocation_owner_leave(&navigation->page.document,
                                    previous_owner);
    if (!refreshed || !navigation_relayout(navigation)) {
        if (retained_value) {
            (void) document_control_value_restore(
                &navigation->page.document, control.node, &value_snapshot);
            (void) document_refresh(&navigation->page.document);
            (void) navigation_relayout(navigation);
        } else {
            /* contenteditable mutates Lexbor text storage in place. Once its
               replacement layout is refused, no incumbent DOM-backed shell
               can remain safely published. */
            navigation_discard_current_page(navigation);
        }
        if (control_handle != 0) controller_abort_edit_events(controller);
        return false;
    }
    if (retained_value) {
        document_control_value_commit(
            &navigation->page.document, &value_snapshot);
        document_control_mark_user_edit(control.node);
    }
    controller->text_edits++;
    if (navigation->page.runtime != NULL && !native_basic) {
        control.node = controller_node_snapshot_resolve(
            controller, control_handle, control.node);
        if (control.node == NULL) {
            controller_abort_edit_events(controller);
            return true;
        }
        /* Re-find the corresponding control after relayout by stable node. */
        for (size_t i = 0; i < navigation->page.layout.control_count; i++) {
            if (navigation->page.layout.controls[i].node == control.node) {
                controller->focus_index = i;
                retain_focus_node(controller, control.node);
                break;
            }
        }
        if (!navigation_dispatch_node_input_event(
                navigation, control.node, "input", data, input_type, value)) {
            return false;
        }
    }
    return true;
}

static bool current_control_value(const BrowserController *controller,
                                  char output[CONTROLLER_EDIT_LIMIT + 1],
                                  size_t *length)
{
    const LayoutDocument *layout = &controller->navigation->page.layout;
    bool control_focus = false;
    size_t index = 0;
    if (!current_focus_region(controller, &control_focus, &index)
        || !control_focus) return false;
    const ControlRegion *control = &layout->controls[index];
    size_t source_length = 0;
    const char *source =
        document_control_value(control->node, &source_length);
    if (source == NULL && control->type == CONTROL_INPUT) {
        source = document_attribute(
            control->node, "value", &source_length);
    }
    if ((control->type == CONTROL_TEXTAREA && !source)
        || control->type == CONTROL_EDITABLE) {
        /* Don't allocate textContent for a large editor only to reject it. */
        source_length = 0;
        size_t visited = 0;
        for (lxb_dom_node_t *at = control->node->first_child; at;
             at = form_tree_next(at, control->node, false)) {
            if (++visited > CONTROLLER_FORM_NODE_LIMIT) return false;
            if (at->type != LXB_DOM_NODE_TYPE_TEXT) continue;
            lexbor_str_t text = lxb_dom_interface_character_data(at)->data;
            if (text.length > CONTROLLER_EDIT_LIMIT - source_length) return false;
            if (!text.length) continue;
            if (memchr(text.data, 0, text.length)) return false;
            memcpy(output + source_length, text.data, text.length);
            source_length += text.length;
        }
    } else if (source) {
        if (source_length > CONTROLLER_EDIT_LIMIT || memchr(source, 0, source_length))
            return false;
        memcpy(output, source, source_length);
    } else source_length = 0;
    output[source_length] = '\0';
    *length = source_length;
    return control->type == CONTROL_INPUT || control->type == CONTROL_TEXTAREA
           || control->type == CONTROL_EDITABLE;
}

bool controller_text_value(const BrowserController *controller,
                           char *output, size_t capacity, size_t *length)
{
    if (controller == NULL || output == NULL || capacity == 0) return false;
#ifdef TILEFINCH_LIBRARY
    if (capacity > CONTROLLER_EDIT_LIMIT && length)
        return current_control_value(controller, output, length);
#endif
    char value[CONTROLLER_EDIT_LIMIT + 1];
    size_t value_length = 0;
    if (!current_control_value(controller, value, &value_length)) return false;
    if (value_length >= capacity) return false;
    memcpy(output, value, value_length + 1);
    if (length != NULL) *length = value_length;
    return true;
}

static bool autocomplete_is_sensitive(lxb_dom_node_t *node)
{
    static const char *const sensitive_tokens[] = {
        "current-password", "new-password", "one-time-code",
        "cc-number", "cc-csc"
    };
    size_t length = 0;
    const char *autocomplete =
        document_attribute(node, "autocomplete", &length);
    if (autocomplete == NULL) return false;
    size_t at = 0;
    while (at < length) {
        while (at < length
               && isspace((unsigned char) autocomplete[at])) at++;
        size_t start = at;
        while (at < length
               && !isspace((unsigned char) autocomplete[at])) at++;
        size_t token_length = at - start;
        for (size_t i = 0;
             i < sizeof(sensitive_tokens) / sizeof(sensitive_tokens[0]);
             i++) {
            size_t wanted = strlen(sensitive_tokens[i]);
            if (token_length == wanted
                && strncasecmp(
                       autocomplete + start,
                       sensitive_tokens[i], wanted) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool controller_text_input_info(
    const BrowserController *controller, ControllerTextInputInfo *info)
{
    if (info == NULL) return false;
    memset(info, 0, sizeof(*info));
    if (controller == NULL || controller->navigation == NULL) return false;
    bool control_focus = false;
    size_t index = 0;
    if (!current_focus_region(controller, &control_focus, &index)
        || !control_focus) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    if (index >= layout->control_count) return false;
    return controller_control_input_info(&layout->controls[index], info);
}

bool controller_control_input_info(const ControlRegion *control, ControllerTextInputInfo *info)
{
    if (!control || !info) return false;
    memset(info, 0, sizeof(*info));
    if (control->type != CONTROL_INPUT
        && control->type != CONTROL_TEXTAREA
        && control->type != CONTROL_EDITABLE) return false;

    info->editable = control->type == CONTROL_EDITABLE
        || (!has_attribute(control->node, "readonly") && !node_effectively_disabled(control->node));
    info->multiline = control->type != CONTROL_INPUT;
    info->voice_allowed = !autocomplete_is_sensitive(control->node);
    if (control->type == CONTROL_INPUT) {
        size_t type_length = 0;
        const char *type =
            document_attribute(control->node, "type", &type_length);
        bool password = type != NULL && type_length == 8
            && strncasecmp(type, "password", 8) == 0;
        info->keyboard_url_mode =
            type != NULL && type_length == 3
            && strncasecmp(type, "url", 3) == 0;
        if (password) info->voice_allowed = false;
    }
    return true;
}

/* User decision 2026-11-11: a PSP has no Enter key, and a phone keyboard's
   Done or Go submits a form with one text field. Forms with more (a user
   name and a password) keep Done as a plain commit, as a phone's Next
   does, so the first field's Done does not send the rest empty. */
bool controller_keyboard_done_submits(const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    bool control_focus = false;
    size_t index = 0;
    if (!current_focus_region(controller, &control_focus, &index)
        || !control_focus) return false;
    const LayoutDocument *layout = &controller->navigation->page.layout;
    if (index >= layout->control_count
        || layout->controls[index].type != CONTROL_INPUT) return false;
    lxb_dom_node_t *input = layout->controls[index].node;
    lxb_dom_node_t *form = form_owner(input);
    if (form == NULL || node_effectively_disabled(input)
        || has_attribute(input, "readonly")
        || !input_blocks_implicit_submission(input)) return false;
    lxb_dom_node_t *submitter = NULL;
    size_t blocking_fields = 0;
    if (!form_implicit_controls(form,
            controller_node_in_native_basic_root(controller, form),
            &submitter, &blocking_fields)) return false;
    return blocking_fields == 1
        && (submitter == NULL || !node_effectively_disabled(submitter));
}

#ifdef TILEFINCH_HOST_VIEWS
bool controller_edit_text(BrowserController *controller, const char *value, size_t length,
                          const char *data, size_t bytes, bool composition)
{
    if (!controller || !value || !data || length > CONTROLLER_EDIT_LIMIT ||
        bytes > CONTROLLER_EDIT_LIMIT || memchr(value, 0, length) ||
        !tilefinch_utf8_valid((const unsigned char *)value, length)) return false;
    char next[CONTROLLER_EDIT_LIMIT + 1], inserted[CONTROLLER_EDIT_LIMIT + 1];
    memcpy(next, value, length);
    next[length] = 0;
    memcpy(inserted, data, bytes);
    inserted[bytes] = 0;
    return set_control_value(controller, next, length, bytes ? inserted : NULL,
        composition ? "insertCompositionText" : bytes ? "insertText" : "deleteContentBackward");
}
#endif

bool controller_replace_text(BrowserController *controller,
                             const char *utf8, size_t length)
{
    if (controller == NULL || utf8 == NULL) return false;
    char previous[CONTROLLER_EDIT_LIMIT + 1];
    size_t previous_length = 0;
    if (!current_control_value(controller, previous, &previous_length)) {
        return false;
    }
    if (length > CONTROLLER_EDIT_LIMIT || memchr(utf8, 0, length)
        || !tilefinch_utf8_valid((const unsigned char *) utf8, length)) return false;
    char value[CONTROLLER_EDIT_LIMIT + 1];
    if (length > 0) memcpy(value, utf8, length);
    value[length] = '\0';
    /* Done with the text unchanged: nothing was typed. */
    ControllerTextInputInfo info;
    if (previous_length == length && memcmp(previous, value, length) == 0)
        return controller_text_input_info(controller, &info) && info.editable;
    /* The keyboard session's Done commits its text as one composition, as
       a phone keyboard's does. */
    if (!set_control_value(controller, value, length, value,
                           "insertCompositionText")) return false;
    /* The native keyboard's Done commits the edit, which is what `change`
       reports: pages enable their Next button or validate on it. */
    lxb_dom_node_t *node = retained_focus_node(controller);
    if (node != NULL && (previous_length != length
                         || memcmp(previous, value, length) != 0)) {
        (void) navigation_dispatch_node_event(
            controller->navigation, node, "change");
    }
    return true;
}

bool controller_insert_text(BrowserController *controller,
                            const char *utf8, size_t length)
{
    if (controller == NULL || utf8 == NULL) return false;
    char value[CONTROLLER_EDIT_LIMIT + 1];
    size_t current = 0;
    if (!current_control_value(controller, value, &current)) return false;
    if (length > CONTROLLER_EDIT_LIMIT - current || memchr(utf8, 0, length)
        || !tilefinch_utf8_valid((const unsigned char *) utf8, length)) return false;
    memcpy(value + current, utf8, length);
    current += length;
    value[current] = '\0';
    char data[CONTROLLER_EDIT_LIMIT + 1];
    memcpy(data, utf8, length);
    data[length] = '\0';
    return set_control_value(controller, value, current, data, "insertText");
}

bool controller_backspace(BrowserController *controller)
{
    if (controller == NULL) return false;
    char value[CONTROLLER_EDIT_LIMIT + 1];
    size_t length = 0;
    if (!current_control_value(controller, value, &length) || length == 0) {
        return false;
    }
    do {
        length--;
    } while (length > 0 && ((unsigned char) value[length] & 0xc0u) == 0x80u);
    value[length] = '\0';
    return set_control_value(controller, value, length, NULL,
                             "deleteContentBackward");
}

bool controller_reveal_focus(BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL
        || controller->viewport_height <= 0) return false;
    LayoutDocument *layout = &controller->navigation->page.layout;
    lxb_dom_node_t *node = retained_focus_node(controller);
    /* Scroll containers first, innermost outward, then the document only
       if the focus is still outside the viewport, as
       scrollIntoView({block:"nearest"}) does. The containers take the
       focus's laid-out geometry, before their own offsets. */
    int lx = 0, ly = 0, lw = 0, lh = 0, shift_x = 0, shift_y = 0;
    bool nested_changed = node != NULL
        && focused_rect_shifted(controller, &lx, &ly, &lw, &lh,
                                &shift_x, &shift_y)
        ? layout_scroll_rect_reveal(layout, node, lx - shift_x,
                                    ly - shift_y, lw, lh)
        : layout_scroll_node_reveal(layout, node);
    int y = 0, height = 0;
    if (!controller_focused_rect(controller, NULL, &y, NULL, &height)) {
        return nested_changed;
    }
    const NavigationEntry *entry = navigation_current(controller->navigation);
    if (entry == NULL) return false;
    int scroll_y = entry->scroll_y;
    /* Scrolling the document never moves viewport-fixed content: a focus
       pinned near the viewport edge must not scroll the page. */
    bool control = false;
    size_t index = 0;
    int fixed_dy = 0;
    if (current_focus_region(controller, &control, &index)
        && fixed_region_offset(layout, control, index,
                               controller->viewport_height, scroll_y,
                               &fixed_dy)) return true;
    int visible_top = scroll_y + controller->focus_margin;
    int visible_bottom = scroll_y + controller->viewport_height
                         - controller->focus_margin;
    int target = scroll_y;
    if (y < visible_top) {
        target = y - controller->focus_margin;
    } else if (y + height > visible_bottom) {
        target = y + height - controller->viewport_height
                 + controller->focus_margin;
    }
    return target == scroll_y
        ? true
        : controller_set_scroll(controller, target,
                                controller->viewport_height)
              || nested_changed;
}

static bool controller_set_scroll(BrowserController *controller, int scroll_y,
                                  int viewport_height)
{
    if (controller == NULL || controller->navigation == NULL
        || viewport_height <= 0) return false;
    int maximum = viewport_max_scroll_css(
        &controller->navigation->viewport,
        controller->navigation->page.layout.height);
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > maximum) scroll_y = maximum;
    return navigation_set_scroll(controller->navigation, scroll_y);
}

/* Whether the document can still move in direction (-1 up, 1 down). */
static bool controller_document_can_scroll(
    const BrowserController *controller, int direction)
{
    const NavigationEntry *entry = navigation_current(controller->navigation);
    if (entry == NULL) return false;
    if (direction < 0) return entry->scroll_y > 0;
    return entry->scroll_y < viewport_max_scroll_css(
        &controller->navigation->viewport,
        controller->navigation->page.layout.height);
}

/* The scroll container a press reaches once the document cannot move that
   way: the one showing the most of the screen, among those that show at
   least half its width and half its height and can still move in
   direction. A desktop reader clicks into such a box first; with no click,
   a page that keeps everything below its header in one inner scroller (an
   app shell one screen tall) would never scroll. *visible_height is how
   much of it the screen shows, for a page step. */
static lxb_dom_node_t *controller_dominant_scroller(
    const BrowserController *controller, int direction, int *visible_height)
{
    const NavigationSession *navigation = controller->navigation;
    const LayoutDocument *layout = &navigation->page.layout;
    const ViewportContext *viewport = &navigation->viewport;
    const NavigationEntry *entry = navigation_current(navigation);
    if (entry == NULL || viewport->css_width <= 0
        || viewport->css_height <= 0) return NULL;
    lxb_dom_node_t *best = NULL;
    long long best_area = 0;
    for (size_t i = 0; i < layout->scroll_container_count; i++) {
        size_t box_index = layout->scroll_containers[i].node_box_index;
        if (box_index >= layout->node_box_count) continue;
        const LayoutNodeBox *box = &layout->node_boxes[box_index];
        if (box->node == NULL || !box->clips_y || box->clip_only_y
            || box->scroll_hidden_y
            || box->client_width * 2 < viewport->css_width
            || box->client_height * 2 < viewport->css_height
            || (direction > 0
                ? box->scroll_y >= box->content_height - box->client_height
                : box->scroll_y <= 0)) continue;
        LayoutScrollPlacement placement;
        (void) layout_node_overflow_placement(layout, box->node,
                                              &placement);
        int left, top, right, bottom;
        layout_node_box_clip_rect(box, box->x + placement.dx,
                                  box->y + placement.dy,
                                  &left, &top, &right, &bottom);
        if (left < placement.clip_left) left = placement.clip_left;
        if (top < placement.clip_top) top = placement.clip_top;
        if (right > placement.clip_right) right = placement.clip_right;
        if (bottom > placement.clip_bottom) bottom = placement.clip_bottom;
        int dy = 0;
        if (!fixed_region_offset(layout, FIXED_REGION_COMMAND,
                                 box->command_start, viewport->css_height,
                                 entry->scroll_y, &dy)) dy = -entry->scroll_y;
        top = controller_add_coordinate(top, dy);
        bottom = controller_add_coordinate(bottom, dy);
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > viewport->css_width) right = viewport->css_width;
        if (bottom > viewport->css_height) bottom = viewport->css_height;
        int width = right - left, height = bottom - top;
        if (width * 2 < viewport->css_width
            || height * 2 < viewport->css_height) continue;
        long long area = (long long) width * height;
        if (area <= best_area) continue;
        best_area = area;
        best = box->node;
        *visible_height = height;
    }
    return best;
}

/* Moves the scroller controller_dominant_scroller picked, and only it:
   what it cannot take is dropped, never chained into the boxes around it
   (an overflow:hidden root among them). A page press with no remainder
   override uses a full page of that scroller. */
static bool controller_scroll_dominant(BrowserController *controller,
                                       int direction, int delta, bool page)
{
    int visible = 0;
    if (controller_document_can_scroll(controller, direction)) return false;
    lxb_dom_node_t *node =
        controller_dominant_scroller(controller, direction, &visible);
    if (node == NULL) return false;
    LayoutDocument *layout = &controller->navigation->page.layout;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL) return false;
    if (page && delta == 0) {
        /* What the screen shows of it, less the overlap a document page
           step keeps. */
        int overlap = visible / 8;
        int minimum_overlap = viewport_device_to_css(
            &controller->navigation->viewport, 16);
        if (overlap < minimum_overlap) overlap = minimum_overlap;
        delta = visible - overlap;
        if (delta < visible / 4) delta = visible / 4;
        delta *= direction;
    }
    int before_x = box->scroll_x, before_y = box->scroll_y;
    long long target = (long long) before_y + delta;
    if (target < 0) target = 0;
    if (target > INT_MAX) target = INT_MAX;
    (void) layout_scroll_node(layout, node, before_x, (int) target);
    if (page) (void) layout_scroll_node_settle(layout, node);
    return box->scroll_y != before_y || box->scroll_x != before_x;
}

bool controller_scroll_by(BrowserController *controller, int delta_y,
                          int viewport_height)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    lxb_dom_node_t *target = retained_pointer_hover_node(controller);
    if (target == NULL) target = retained_focus_node(controller);
    int css_delta = viewport_device_to_css(
        &controller->navigation->viewport, delta_y);
    if (css_delta == 0) return true;
    int remaining_y = css_delta;
    bool nested = target != NULL && layout_scroll_node_chain(
        &controller->navigation->page.layout, target, 0, css_delta,
        NULL, &remaining_y);
    if (remaining_y == 0) return nested;
    const NavigationEntry *entry = navigation_current(controller->navigation);
    if (entry == NULL) return nested;
    if (controller_scroll_dominant(
            controller, remaining_y < 0 ? -1 : 1, remaining_y, false)) return true;
    long long requested = (long long) entry->scroll_y + remaining_y;
    if (requested < 0) requested = 0;
    if (requested > INT_MAX) requested = INT_MAX;
    return controller_set_scroll(controller, (int) requested,
                                 viewport_height) || nested;
}

bool controller_scroll_settle(BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    lxb_dom_node_t *target = retained_pointer_hover_node(controller);
    if (target == NULL) target = retained_focus_node(controller);
    return target != NULL && layout_scroll_node_settle(
        &controller->navigation->page.layout, target);
}

LayoutCursor controller_pointer_cursor(const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) {
        return LAYOUT_CURSOR_AUTO;
    }
    lxb_dom_node_t *node = retained_pointer_hover_node(controller);
    return layout_cursor_for_node(
        &controller->navigation->page.stylesheet, node);
}

LayoutScrollbarWidth controller_root_scrollbar_width(
    const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL) {
        return LAYOUT_SCROLLBAR_AUTO;
    }
    return layout_root_scrollbar_width(
        &controller->navigation->page.layout,
        &controller->navigation->page.stylesheet);
}

bool controller_scroll_step(BrowserController *controller, int direction,
                            unsigned held_frames, int viewport_height)
{
    if (direction != -1 && direction != 1) return false;
    unsigned acceleration = held_frames / 6u;
    if (acceleration > 10u) acceleration = 10u;
    int amount = 8 + (int) acceleration * 4;
    return controller_scroll_by(controller, direction * amount,
                                viewport_height);
}

/* Horizontal paint extent of a fixed range, bounded so a fixed app shell
   cannot make a page press walk the whole display list. */
static bool controller_range_spans_width(const LayoutDocument *layout,
                                         size_t start, size_t end,
                                         int viewport_width)
{
    if (viewport_width <= 0) return false;
    if (end > layout->count) end = layout->count;
    if (end <= start) return false;
    if (end - start > CONTROLLER_PAGE_OBSTRUCTION_SCAN) return true;
    int left = INT_MAX, right = INT_MIN;
    for (size_t i = start; i < end; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->width <= 0 || command->height <= 0) continue;
        if (command->x < left) left = command->x;
        int command_right = controller_add_coordinate(
            command->x, command->width);
        if (command_right > right) right = command_right;
    }
    if (left < 0) left = 0;
    if (right > viewport_width) right = viewport_width;
    return right > left && right - left >= viewport_width / 2;
}

/* Classify one viewport band [top, bottom) as a bar pinned at the top or
   the bottom of the viewport. On a 272-pixel screen a mobile header plus
   its ad slot legitimately covers half of it, so only bands taller than
   two thirds of the viewport (open menus, dialogs, full-screen shells) are
   ignored as not being bars. */
static bool controller_page_bar_height(int height, int viewport_height)
{
    return height > 0 && height <= viewport_height - viewport_height / 3;
}

/* One full-width band [top, bottom) a pinned bar covers on screen. */
typedef struct {
    int top;
    int bottom;
} ControllerPageBar;

static void controller_note_page_bar(int top, int bottom,
                                     int viewport_height,
                                     ControllerPageBar *bars, size_t *count)
{
    if (bottom <= top || bottom <= 0 || top >= viewport_height
        || !controller_page_bar_height(bottom - top, viewport_height)
        || *count >= LAYOUT_FIXED_RANGE_LIMIT + LAYOUT_STICKY_RANGE_LIMIT)
        return;
    bars[(*count)++] = (ControllerPageBar) { top, bottom };
}

/* Height of the viewport hidden behind position:fixed bars and stuck
   position:sticky bars at the top and bottom edge when the document is
   scrolled to scroll_y. Only bars spanning at least half the viewport width
   count, so floating buttons and side rails never shorten a page step. A
   bar starting in the top quarter covers down to its bottom, and bars
   stacked onto it (touching or overlapping what is already covered) extend
   it: washingtonpost.com pins its header, its section tabs and a breaking-
   news banner one under the other. The bottom edge is the mirror image. */
void controller_page_obstructions(const LayoutDocument *layout,
                                  int scroll_y, int viewport_width,
                                  int viewport_height, int *covered_top,
                                  int *covered_bottom)
{
    *covered_top = 0;
    *covered_bottom = 0;
    if (layout == NULL || viewport_height <= 0) return;
    ControllerPageBar bars[LAYOUT_FIXED_RANGE_LIMIT
                           + LAYOUT_STICKY_RANGE_LIMIT];
    size_t bar_count = 0;
    for (size_t i = 0; i < layout->fixed_count; i++) {
        const FixedRange *range = &layout->fixed_ranges[i];
        if (!controller_page_bar_height(range->height, viewport_height)
            || (range->scroll_end != INT_MAX
                && scroll_y >= range->scroll_end)) continue;
        int top = range->from_bottom
            ? viewport_height - range->inset - range->height
            : range->inset;
        int bottom = controller_add_coordinate(top, range->height);
        if (!controller_range_spans_width(
                layout, range->command_start, range->command_end,
                viewport_width)) continue;
        controller_note_page_bar(top, bottom, viewport_height, bars,
                                 &bar_count);
    }
    for (size_t i = 0; i < layout->sticky_count; i++) {
        const StickyRange *range = &layout->sticky_ranges[i];
        if (range->scrollport_box_plus_one != 0) continue;
        int offset = layout_sticky_offset(layout, range, scroll_y, viewport_height);
        if (offset == 0) continue;
        int top = controller_add_coordinate(
            controller_add_coordinate(range->origin_y, offset), -scroll_y);
        int bottom = controller_add_coordinate(
            controller_add_coordinate(range->bottom_y, offset), -scroll_y);
        if (!controller_page_bar_height(bottom - top, viewport_height)
            || !controller_range_spans_width(
                layout, range->command_start, range->command_end,
                viewport_width)) continue;
        controller_note_page_bar(top, bottom, viewport_height, bars,
                                 &bar_count);
    }
    /* Each pass adds at least one bar or stops: at most bar_count passes. */
    int top_edge = viewport_height / 4;
    int bottom_edge = viewport_height - viewport_height / 4;
    for (size_t pass = 0; pass < bar_count; pass++) {
        bool grew = false;
        for (size_t i = 0; i < bar_count; i++) {
            const ControllerPageBar *bar = &bars[i];
            bool anchored = bar->top <= top_edge
                            || bar->top <= *covered_top;
            if (anchored && bar->bottom > *covered_top
                && bar->bottom < viewport_height) {
                *covered_top = bar->bottom;
                grew = true;
            }
        }
        if (!grew) break;
    }
    for (size_t pass = 0; pass < bar_count; pass++) {
        bool grew = false;
        int covered_from = viewport_height - *covered_bottom;
        for (size_t i = 0; i < bar_count; i++) {
            const ControllerPageBar *bar = &bars[i];
            bool anchored = bar->bottom >= bottom_edge
                            || bar->bottom >= covered_from;
            if (anchored && bar->top < covered_from && bar->top > 0
                && bar->top >= *covered_top) {
                covered_from = bar->top;
                *covered_bottom = viewport_height - bar->top;
                grew = true;
            }
        }
        if (!grew) break;
    }
}

int controller_page_step(const LayoutDocument *layout,
                         const ViewportContext *viewport, int scroll_y,
                         int direction)
{
    if (viewport == NULL || viewport->css_height <= 0) return 0;
    int viewport_height = viewport->css_height;
    int overlap = viewport_height / 8;
    int minimum_overlap = viewport_device_to_css(viewport, 16);
    if (overlap < minimum_overlap) overlap = minimum_overlap;
    int step = viewport_height - overlap;
    if (step <= 0) return 0;
    /* Like browsers, step by the part of the viewport that bars pinned to
       its top and bottom edges leave visible, judged where the step lands
       (a sticky header only sticks once the page has scrolled). Content
       would otherwise scroll under a header without ever being seen. The
       step never drops below a quarter of the viewport. */
    long long landing = (long long) scroll_y
                        + (direction < 0 ? -(long long) step : step);
    if (landing < 0) landing = 0;
    if (landing > INT_MAX) landing = INT_MAX;
    int covered_top = 0, covered_bottom = 0;
    controller_page_obstructions(layout, (int) landing, viewport->css_width,
                                 viewport_height, &covered_top,
                                 &covered_bottom);
    if (covered_top == 0 && covered_bottom == 0) return step;
    int visible = viewport_height - covered_top - covered_bottom;
    int visible_overlap = visible / 8;
    if (visible_overlap < minimum_overlap) visible_overlap = minimum_overlap;
    int obstructed = visible - visible_overlap;
    int minimum = viewport_height / 4;
    if (obstructed < minimum) obstructed = minimum;
    return obstructed < step ? obstructed : step;
}

bool controller_scroll_page(BrowserController *controller, int direction,
                            int viewport_height)
{
    if ((direction != -1 && direction != 1) || viewport_height <= 0) {
        return false;
    }
    if (controller == NULL || controller->navigation == NULL) return false;
    const ViewportContext *viewport = &controller->navigation->viewport;
    int css_overlap = viewport->css_height / 8;
    int minimum_overlap = viewport_device_to_css(viewport, 16);
    if (css_overlap < minimum_overlap) css_overlap = minimum_overlap;
    const NavigationEntry *entry = navigation_current(controller->navigation);
    if (entry == NULL) return false;
    /* A nested scroller under the pointer or focus takes the plain step;
       pinned bars only shorten the document's own step. */
    int requested_delta = direction * (viewport->css_height - css_overlap);
    lxb_dom_node_t *target = retained_pointer_hover_node(controller);
    if (target == NULL) target = retained_focus_node(controller);
    int remaining_y = requested_delta;
    bool nested = target != NULL && layout_scroll_node_chain(
        &controller->navigation->page.layout, target,
        0, requested_delta, NULL, &remaining_y);
    if (nested) {
        nested |= layout_scroll_node_settle(
            &controller->navigation->page.layout, target);
    }
    if (remaining_y == 0) return nested;
    int dominant_delta = remaining_y == requested_delta ? 0 : remaining_y;
    if (controller_scroll_dominant(controller, direction, dominant_delta, true))
        return true;
    if (remaining_y == requested_delta) {
        remaining_y = direction * controller_page_step(
            &controller->navigation->page.layout, viewport,
            entry->scroll_y, direction);
    }
    long long requested = (long long) entry->scroll_y + remaining_y;
    if (requested < 0) requested = 0;
    if (requested > INT_MAX) requested = INT_MAX;
    return controller_set_scroll(controller, (int) requested,
                                 viewport_height) || nested;
}

int controller_page_press_preview_step(const BrowserController *controller)
{
    if (controller == NULL || controller->navigation == NULL
        || controller->focus_handle != 0 || controller->focus_node != NULL
        || controller->pointer_hover_handle != 0
        || controller->pointer_hover_node != NULL) return 0;
    const ViewportContext *viewport = &controller->navigation->viewport;
    int css_overlap = viewport->css_height / 8;
    int minimum_overlap = viewport_device_to_css(viewport, 16);
    if (css_overlap < minimum_overlap) css_overlap = minimum_overlap;
    return viewport->css_height - css_overlap;
}

bool controller_scroll_to_top(BrowserController *controller,
                              int viewport_height)
{
    return controller_set_scroll(controller, 0, viewport_height);
}

bool controller_scroll_to_bottom(BrowserController *controller,
                                 int viewport_height)
{
    if (controller == NULL || controller->navigation == NULL) return false;
    return controller_set_scroll(controller,
                                 controller->navigation->page.layout.height,
                                 viewport_height);
}

bool controller_execute_action(BrowserController *controller,
                               const ControllerAction *action,
                               size_t maximum_bytes, long timeout_ms)
{
    return controller_execute_action_handoff(
        controller, action, maximum_bytes, timeout_ms, NULL, 0);
}

bool controller_execute_action_handoff(
    BrowserController *controller, const ControllerAction *action,
    size_t maximum_bytes, long timeout_ms, char *adapter_redirect,
    size_t redirect_capacity)
{
    if (adapter_redirect != NULL && redirect_capacity != 0)
        adapter_redirect[0] = '\0';
    if (controller == NULL || controller->navigation == NULL
        || action == NULL
        || (action->type != CONTROLLER_ACTION_NAVIGATE
            && action->type != CONTROLLER_ACTION_FORM_SUBMIT)) return false;
    NavigationSession *navigation = controller->navigation;
    ControllerAction copy = *action;
    const NavigationEntry *current = navigation_current(navigation);
    if (current != NULL) {
        snprintf(navigation->pending_navigation_referer,
                 sizeof(navigation->pending_navigation_referer), "%s",
                 current->url);
    }
    navigation->pending_navigation_user_activated =
        action->navigation_source == CONTROLLER_NAVIGATION_USER;
    uint64_t generation = navigation_begin(navigation);
    const char *method = copy.type == CONTROLLER_ACTION_FORM_SUBMIT
                         ? copy.method : "GET";
    bool loaded = navigation_load_request_handoff(
        navigation, generation, copy.url, method,
        copy.body_length == 0 ? NULL : controller_action_body(&copy),
        copy.body_length,
        copy.content_type[0] == '\0' ? NULL : copy.content_type,
        maximum_bytes, timeout_ms,
        navigation->viewport.device_width == 0
          ? 480 : navigation->viewport.device_width,
        navigation->fonts, navigation->images, true,
        adapter_redirect, redirect_capacity);
    if (loaded) {
        controller->focus_kind = CONTROLLER_FOCUS_NONE;
        controller->focus_index = 0;
        controller->focus_node = NULL;
        controller->focus_handle = 0;
        controller->has_authored_focus_outline = false;
        clear_link_focus_identity(controller);
        controller->pointer_node = NULL;
        controller->pointer_hover_node = NULL;
        controller->pointer_hover_handle = 0;
    }
    return loaded;
}
