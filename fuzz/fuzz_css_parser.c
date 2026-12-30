/* Airlock LibFuzzer target: CSS stylesheet parser, @scope / :is / :has /
   @property / @keyframes / color & font shorthands. Asserts zero budget leaks
   after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/layout.h"
#include "tilefinch/style.h"
#include "style_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tilefinch_fuzz_css_parser_one_input(const uint8_t *data, size_t size)
{
    if (size > 32u * 1024u) size = 32u * 1024u;
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    static const char prefix[] =
        "<!doctype html><head><style>";
    static const char suffix[] =
        "</style></head><body><div class='card a b' id=x>"
        "<span class='limit b'>ok</span><a href='#'>link</a>"
        "<input type=checkbox checked></div></body>";
    size_t html_len = sizeof(prefix) - 1u + size + sizeof(suffix) - 1u;
    char *html = malloc(html_len + 1u);
    if (html == NULL) {
        (void) budget_uninstall_lexbor(&budget);
        return 0;
    }
    memcpy(html, prefix, sizeof(prefix) - 1u);
    if (size != 0) memcpy(html + sizeof(prefix) - 1u, data, size);
    memcpy(html + sizeof(prefix) - 1u + size, suffix, sizeof(suffix) - 1u);
    html[html_len] = '\0';

    PocDocument doc = {0};
    if (document_parse(&doc, &budget, html, html_len, 32)) {
        Stylesheet sheet = {0};
        if (stylesheet_build(&sheet, &budget, &doc, 480)) {
            lxb_dom_node_t *root = lxb_dom_interface_node(doc.html);
            if (root != NULL) {
                (void) style_for_node(&sheet, root, NULL);
            }
            if (size > 0 && size <= 1024u) {
                uint32_t color_out = 0;
                uint8_t alpha_out = 0;
                (void) style_parse_color_with_alpha(
                    &sheet, (const char *) data, size, &color_out, &alpha_out);
                ComputedStyle tmp = layout_initial_root_style();
                (void) style_parse_font_shorthand(
                    &sheet, (const char *) data, size, &tmp);
            }
        }
        stylesheet_destroy(&sheet);
    }
    document_destroy(&doc);
    free(html);
    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_css_parser leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_css_parser_one_input(data, size);
}
#endif
