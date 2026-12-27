#ifndef TILEFINCH_STYLE_CSSOM_H
#define TILEFINCH_STYLE_CSSOM_H

/* The narrow part of the style internals that the CSSOM and computed-style
   bindings (js_dom_bindings.c) use: the bounded math parser behind
   computed-value serialization, @property registration rules, easing and
   font-shorthand validation, container-query units, and the paint stacks.
   Style translation units get it through style_internal.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/style.h"
#include "style_paint_internal.h"

/* Math programs: the instruction set a compiled calc()/min()/max()/clamp()
   runs, and the parser that builds it. */
enum {
    STYLE_MATH_PUSH_AFFINE,
    STYLE_MATH_ADD,
    STYLE_MATH_SUBTRACT,
    STYLE_MATH_SCALE,
    STYLE_MATH_DIVIDE,
    STYLE_MATH_MINIMUM,
    STYLE_MATH_MAXIMUM,
    STYLE_MATH_CLAMP,
    STYLE_MATH_PUSH_ANCHOR,
    STYLE_MATH_PUSH_ANCHOR_SIZE,
    /* round(), mod(), rem() and abs(), as `reserved` tells. */
    STYLE_MATH_STEP
};

#define STYLE_MATH_ALLOW_ANCHOR UINT8_C(1)
#define STYLE_MATH_ALLOW_ANCHOR_SIZE UINT8_C(2)
/* Intern a program even for a value that a plain length could hold. */
#define STYLE_LENGTH_KEEP_PROGRAM UINT8_C(4)

struct StyleMathInstruction {
    int32_t a;
    int32_t b;
    uint8_t op;
    uint8_t reserved[3];
};

/* Terms that percentages or anchors keep from being added up at once; the
   others take one node however many there are. */
#define STYLE_MATH_NODE_LIMIT 48u
#define STYLE_MATH_STACK_LIMIT STYLE_MATH_NODE_LIMIT
/* Each level is a recursion of the parser. */
#define STYLE_MATH_NESTING_LIMIT 64u
/* Different programs of one sheet, whose pool grows in its budget; bounded
   by the tagged length and by StyleMathProgram.first. */
#define STYLE_MATH_PROGRAM_LIMIT 16384u
#define STYLE_MATH_INSTRUCTION_LIMIT 65535u
#define STYLE_RADIAN_DEGREES 57.29577951308232

/* Percentages are lengths that wait for their basis; asking for the type
   PERCENT means one alone, for values that take no length. */
typedef enum {
    STYLE_MATH_TYPE_NUMBER,
    STYLE_MATH_TYPE_LENGTH,
    STYLE_MATH_TYPE_ANGLE,
    STYLE_MATH_TYPE_TIME,
    STYLE_MATH_TYPE_PERCENT
} StyleMathType;

typedef enum {
    STYLE_MATH_NODE_VALUE,
    STYLE_MATH_NODE_ADD,
    STYLE_MATH_NODE_SUBTRACT,
    STYLE_MATH_NODE_SCALE,
    STYLE_MATH_NODE_DIVIDE,
    STYLE_MATH_NODE_MINIMUM,
    STYLE_MATH_NODE_MAXIMUM,
    STYLE_MATH_NODE_CLAMP,
    STYLE_MATH_NODE_STEP,
    STYLE_MATH_NODE_ANCHOR,
    STYLE_MATH_NODE_ANCHOR_SIZE
} StyleMathNodeOp;

/* A number, pixels and a percentage, degrees or milliseconds in a and b; or
   an operation on the nodes `left`, `right` and `third`. An anchor has its
   fallback in `left` (or STYLE_MATH_NODE_LIMIT), its side or size in `right`
   and its name in `third`. */
typedef struct {
    double a;
    double b;
    uint8_t op;
    uint8_t type;
    uint8_t left;
    uint8_t right;
    uint8_t third;
} StyleMathNode;

/* What relative units are measured in, pixels. */
typedef struct {
    int em;
    int rem;
    int ch;
    int viewport_width;
    int viewport_height;
} StyleMathBasis;

typedef struct {
    const Stylesheet *sheet;
    const char *text;
    size_t length;
    size_t at;
    unsigned nesting;
    size_t node_count;
    StyleMathBasis basis;
    uint8_t allow_anchor;
    bool failed;
    StyleMathNode nodes[STYLE_MATH_NODE_LIMIT];
} StyleMathParser;

typedef struct {
    StyleMathInstruction instructions[STYLE_MATH_NODE_LIMIT];
    size_t count;
    uint8_t stack_depth;
    bool has_percent;
    bool has_anchor;
} StyleMathCandidate;

/* Whether a value begins with a math function. */
bool style_math_function(const char *text, size_t length);
/* A math function that depends on nothing and is not below zero as the plain
   length, percentage, angle, time or, with `number`, number it is: the
   length written to `output`, or 0. */
size_t style_math_literal(const char *text, size_t length, bool number,
                          char *output, size_t capacity);
/* The basis of the element under resolution. */
StyleMathBasis style_math_basis(const Stylesheet *sheet);
/* One of a length unit in pixels. */
bool style_length_unit(const Stylesheet *sheet, const StyleMathBasis *basis,
                       const char *unit, size_t length, double *pixels);
/* A number, percentage, angle (degrees) or time (milliseconds), literal or
   of a math function. */
bool style_math_scalar(const Stylesheet *sheet, const char *text,
                       size_t length, StyleMathType type, double *value);
/* A length known at once, in pixels plus a percentage; without `percent` a
   percentage is refused. No basis means the one of the element under
   resolution. */
bool style_math_length(const Stylesheet *sheet, const char *text,
                       size_t length, const StyleMathBasis *basis,
                       double *pixels, double *percent);
/* A length with its percentages taken of `reference`. */
bool style_math_used_length(const Stylesheet *sheet, const char *text,
                            size_t length, int reference, int *pixels);

/* The one set of registration rules @property and CSS.registerProperty()
   share. The cascade computes only <length> as a type; any other valid
   syntax keeps its initial value and inheritance as an untyped token
   stream. */
typedef enum {
    STYLE_REGISTRATION_INVALID = 0,
    STYLE_REGISTRATION_UNIVERSAL,
    STYLE_REGISTRATION_LENGTH,
    STYLE_REGISTRATION_UNTYPED
} StyleRegistrationSyntax;
/* `syntax` is the unquoted syntax string; `initial` is NULL when no initial
   value was given. INVALID when the name is not a custom property name, the
   syntax string does not parse, a non-universal syntax has no initial value,
   or a <length> initial value is not computationally independent. */
StyleRegistrationSyntax style_registered_property_check(
    const char *name, size_t name_length,
    const char *syntax, size_t syntax_length,
    const char *initial, size_t initial_length);

/* style_values.c */
/* One CSS <easing-function> (a keyword, cubic-bezier(), steps() or
   linear()) checked against its grammar and serialized as computed values
   are: keywords lower-case, numbers canonical, arguments separated by
   ", ". The one validator behind transition-timing-function, the
   transition shorthand and, through __tilefinchTimingFunction, CSS
   animations and Element.animate(). False for an invalid value or one
   whose serialization does not fit `output_size`. */
bool style_timing_function(const char *text, size_t length,
                           char *output, size_t output_size);
bool style_parse_font_shorthand(const Stylesheet *sheet, const char *text, size_t length, ComputedStyle *font);
bool style_inline_font_family(const Stylesheet *sheet, lxb_dom_node_t *node,
                              char *output, size_t capacity);

/* style_queries.c: sets the container-query length units (cqw, cqh, ...)
   for `node` from its nearest size container; for its generated box, that
   may be `node` itself. */
void style_container_units_for_node(Stylesheet *sheet, lxb_dom_node_t *node,
                                    PseudoElement pseudo);

#endif /* TILEFINCH_STYLE_CSSOM_H */
