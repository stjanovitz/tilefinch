/* :hover and :active: which elements the kept rules ask the state of. The
   state itself is a marker attribute (navigation_set_pointer_state). */

#include "style_internal.h"
#include "style_match_internal.h"

#include <ctype.h>
#include <string.h>

/* Deeper functions are taken to match. */
#define POINTER_FUNCTION_DEPTH 8u

static bool pointer_combinator(char value)
{
    return value == '>' || value == '+' || value == '~' || value == ','
        || isspace((unsigned char) value);
}

/* Past the '[...]' or '(...)' that opens at `at`. */
static size_t pointer_block_end(const char *text, size_t length, size_t at)
{
    size_t depth = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (value == '\\') at++;
        else if (quote != 0) quote = value == quote ? 0 : quote;
        else if (value == '"' || value == '\'') quote = value;
        else if (value == '(' || value == '[') depth++;
        else if ((value == ')' || value == ']') && --depth == 0) return at + 1u;
    }
    return length;
}

/* Where the compound around `at` ends, in the function it is in. */
static size_t pointer_compound_end(const char *text, size_t length, size_t at)
{
    while (at < length && !pointer_combinator(text[at]) && text[at] != ')')
        at = text[at] == '(' || text[at] == '['
            ? pointer_block_end(text, length, at)
            : at + (text[at] == '\\' ? 2u : 1u);
    return at < length ? at : length;
}

/* Whether some `state` ("hover") of the selector is asked of `node`, which
   carries it. Outside functions, what comes before the state and the rest of
   its compound have to match. Inside one, its own compound has to, and so
   does what comes before the function, except for :has(), whose argument
   matches other elements than the text before it. */
static bool pointer_selector_asks(const char *text, size_t length,
                                  const char *state, lxb_dom_node_t *node)
{
    size_t state_length = strlen(state);
    size_t start[POINTER_FUNCTION_DEPTH + 1u] = {0};
    size_t depth = 0, function = 0;
    bool has = false;
    for (size_t at = 0; at < length;) {
        char value = text[at];
        if (value == '\\') {
            at += 2u;
        } else if (value == '[') {
            at = pointer_block_end(text, length, at);
        } else if (value == '(') {
            if (depth == POINTER_FUNCTION_DEPTH) return true;
            has |= at >= 4u && memcmp(text + at - 4u, ":has", 4u) == 0;
            start[++depth] = ++at;
        } else if (value == ')') {
            if (depth != 0) depth--;
            if (depth == 0) has = false;
            at++;
        } else if (value == ':') {
            size_t name = at + 1u;
            size_t end = skip_selector_identifier(text, length, name);
            if (depth == 0) function = at;
            if (end == name + state_length
                && memcmp(text + name, state, state_length) == 0) {
                size_t from = depth == 0 ? 0 : start[depth];
                size_t to = pointer_compound_end(text, length, end);
                bool asks = style_selector_matches(node, text + from,
                                                   to - from);
                if (asks && depth != 0 && !has && function != 0
                    && !pointer_combinator(text[function - 1u]))
                    asks = style_selector_matches(node, text, function);
                if (asks) return true;
            }
            at = end > at ? end : at + 1u;
        } else {
            at++;
            if (depth != 0 && pointer_combinator(value)) start[depth] = at;
        }
    }
    return false;
}

bool stylesheet_pointer_state_selects(Stylesheet *sheet, lxb_dom_node_t *node,
                                      bool active)
{
    if (sheet == NULL || node == NULL || !sheet->has_pointer_rules)
        return false;
    if (!stylesheet_prepare_pointer_rule_index(sheet)) return true;
    for (size_t i = 0; i < sheet->pointer_rule_count; i++) {
        const StyleRule *rule = &sheet->rules[sheet->pointer_rule_indices[i]];
        if (pointer_selector_asks(rule->selector, rule->selector_length,
                                  active ? "active" : "hover", node))
            return true;
    }
    return false;
}
