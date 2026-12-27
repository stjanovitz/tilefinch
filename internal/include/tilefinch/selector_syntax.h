#ifndef TILEFINCH_SELECTOR_SYNTAX_H
#define TILEFINCH_SELECTOR_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>

/* Whether `text` (UTF-8, `length` bytes) parses as a selector list by the
   Selectors Level 4 grammar, as DOM's "parse a selector" requires before
   querySelector(), matches() and closest() may run, and as a style rule
   requires to apply at all. Comments and namespace prefixes are refused:
   selector_text_normalize() takes out those that mean nothing. Linear in
   `length`; nesting of functional pseudo-classes is capped at
   SELECTOR_SYNTAX_NESTING_LIMIT. */
#define SELECTOR_SYNTAX_NESTING_LIMIT 32u

/* Entries of :is() and :where() may be invalid, and ::-webkit- names
   unknown: what a page's own selectors may hold, but not what a feature
   test asks about. */
#define SELECTOR_SYNTAX_FORGIVING 1u
/* What `@supports selector()` asks: one selector, of which every part has an
   effect here. */
#define SELECTOR_SYNTAX_SUPPORTS 4u
/* A selector may begin with a combinator, as in a nested rule. */
#define SELECTOR_SYNTAX_RELATIVE 2u

bool selector_syntax_valid_mode(const char *text, size_t length,
                                unsigned mode);

static inline bool selector_syntax_valid(const char *text, size_t length)
{
    return selector_syntax_valid_mode(text, length, 0);
}

/* What follows `word` in a list whose words each stand after a space and
   end in one or in a ":", or NULL. */
const char *selector_word_find(const char *list, const char *word,
                               size_t length);

/* One loop over the text that sees most selectors to be valid and already
   normal: only names, classes, IDs and combinators. False decides nothing. */
bool selector_syntax_plain(const char *text, size_t length);

/* Whether selector_text_normalize() would leave the text as it is. */
bool selector_text_is_normal(const char *text, size_t length, bool nested);

/* Writes the selector list in the one spelling the matcher reads: comments
   and `*|` prefixes taken out, pseudo names in lower case, what the end of
   the text leaves open closed, and `&` as `:scope` unless `nested`. `out`
   holds 6 * length + 1 bytes; returns the number written. */
size_t selector_text_normalize(const char *text, size_t length, char *out,
                               bool nested);

#endif
