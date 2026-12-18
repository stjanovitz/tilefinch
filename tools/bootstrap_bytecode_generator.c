#include <quickjs.h>
#include <brotli/encode.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#define tilefinch_process_id _getpid
#else
#include <unistd.h>
#define tilefinch_process_id getpid
#endif

/* Strict C11 builds do not always expose the POSIX path limit. The
   generator already rejects any path that does not fit these buffers. */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    const char *source_symbol;
    const char *file_name;
    const char *source_name;
    const char *bytecode_symbol;
    /* `source` is the compact text that is embedded and compiled; `original`
       is the authored file, kept only to verify that compaction preserved
       the program (see compact_source). */
    char *source;
    size_t source_length;
    char *original;
    size_t original_length;
    /* The shipping PSP build's compact text: the authored file with its
       test-probe regions blanked (strip_test_probes), or NULL when the file
       has none and both builds embed `source`. */
    char *shipping_source;
    size_t shipping_source_length;
} BootstrapInput;

#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)                                   \
    {#source_symbol, file_name, source_name, #bytecode_symbol,              \
     NULL, 0, NULL, 0, NULL, 0},
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)           \
    {#source_symbol, file_name, source_name, NULL, NULL, 0, NULL, 0, NULL, 0},
/* Generate every optional module regardless of the build running this tool. */
#define TILEFINCH_GENERATING_BOOTSTRAP 1
static BootstrapInput inputs[] = {
#include "../src/bootstrap/sources.def"
};
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE

static const size_t input_count = sizeof(inputs) / sizeof(inputs[0]);

/* The modules whose atoms are pinned (BOOTSTRAP_PINNED_ATOMS). */
#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)
#define BOOTSTRAP_PINNED_ATOMS(source_symbol) #source_symbol,
static const char *const pinned_sources[] = {
#include "../src/bootstrap/sources.def"
};
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE

static int pinned_source(const BootstrapInput *input)
{
    for (size_t i = 0; i < sizeof(pinned_sources) / sizeof(pinned_sources[0]);
         i++) {
        if (strcmp(pinned_sources[i], input->source_symbol) == 0) return 1;
    }
    return 0;
}

static uint64_t source_hash(const char *source, size_t length)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < length; i++) {
        hash ^= (unsigned char) source[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static int make_path(char *output, size_t capacity, const char *directory,
                     const char *file_name)
{
    int length = snprintf(output, capacity, "%s/%s", directory, file_name);
    return length > 0 && (size_t) length < capacity;
}

static int make_suffix_path(char *output, size_t capacity, const char *path,
                            const char *suffix)
{
    int length = snprintf(output, capacity, "%s%s", path, suffix);
    return length > 0 && (size_t) length < capacity;
}

/*
 * Compact an authored bootstrap source for embedding.
 *
 * The embedded text is consumed by exactly one thing: the source-fallback
 * compile when bytecode restore is unavailable. Leading indentation, trailing
 * whitespace and comments cost EBOOT bytes and lexing time there and nothing
 * else, so they are dropped. Every newline is preserved, which keeps the
 * line numbers in bootstrap stack traces correct. Strings, template
 * literals (including their nested `${}` code) and regular-expression
 * literals are copied byte for byte.
 *
 * The scanner is deliberately simple; its regular-expression heuristic
 * (a `/` after an operator, punctuator or expression keyword starts a
 * literal) is the classic one. It is safe because the generator refuses to
 * emit anything unless the bytecode compiled from the compact text is
 * identical to the bytecode compiled from the authored text once debug
 * information is stripped from both.
 */
typedef enum {
    SCAN_CODE,
    SCAN_LINE_COMMENT,
    SCAN_BLOCK_COMMENT,
    SCAN_SINGLE_QUOTE,
    SCAN_DOUBLE_QUOTE,
    SCAN_TEMPLATE,
    SCAN_REGEX
} ScanState;

#define TEMPLATE_NESTING_LIMIT 32

static int is_identifier_byte(unsigned char byte)
{
    return (byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z')
        || (byte >= 'a' && byte <= 'z') || byte == '_' || byte == '$'
        || byte >= 0x80;
}

static int regex_allowed_after(const char *output, size_t length)
{
    size_t at = length;
    while (at > 0 && (output[at - 1] == ' ' || output[at - 1] == '\t'
                      || output[at - 1] == '\n' || output[at - 1] == '\r'))
        at--;
    if (at == 0) return 1;
    unsigned char previous = (unsigned char) output[at - 1];
    if (is_identifier_byte(previous)) {
        size_t start = at;
        while (start > 0 && is_identifier_byte((unsigned char) output[start - 1]))
            start--;
        static const char *const keywords[] = {
            "return", "typeof", "case", "do", "else", "in", "of", "new",
            "delete", "void", "throw", "instanceof", "yield", "await"
        };
        size_t word_length = at - start;
        for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
            if (word_length == strlen(keywords[i])
                && memcmp(output + start, keywords[i], word_length) == 0)
                return 1;
        }
        return 0;
    }
    if (previous == ')' || previous == ']' || previous == '}') return 0;
    return 1;
}

static void trim_trailing_blanks(char *output, size_t *length)
{
    while (*length > 0
           && (output[*length - 1] == ' ' || output[*length - 1] == '\t'))
        (*length)--;
}

/* The test-probe directives (strip_test_probes). */
#define TEST_PROBES_BEGIN "//#if TEST_PROBES"
#define TEST_PROBES_END "//#endif"

/* The 1-based line of byte `at`. Only error messages ask. */
static size_t line_of(const char *input, size_t at)
{
    size_t line = 1;
    for (size_t i = 0; i < at; i++)
        if (input[i] == '\n') line++;
    return line;
}

/* Whether the line comment at `at` (its `//`) reads as a directive: `#`
   after the slashes, with or without blanks between. */
static int directive_comment_at(const char *input, size_t length, size_t at)
{
    size_t k = at + 2;
    while (k < length && (input[k] == ' ' || input[k] == '\t')) k++;
    return k < length && input[k] == '#';
}

/* Whether the line starting at `at` reads as a directive line once its
   indentation is skipped. */
static int directive_line_at(const char *input, size_t length, size_t at)
{
    while (at < length && (input[at] == ' ' || input[at] == '\t')) at++;
    return at + 1 < length && input[at] == '/' && input[at + 1] == '/'
        && directive_comment_at(input, length, at);
}

/* A directive-like line that starts inside a literal or comment: the
   strip would honour it there and give the two copies different strings
   or comments, so it is refused. */
static int refuse_directive_inside(const char *input, size_t length,
                                   size_t at, ScanState state,
                                   const char *name)
{
    if (!directive_line_at(input, length, at)) return 1;
    fprintf(stderr, "%s:%zu: test-probe directive inside a %s; a directive "
            "line must be code\n", name, line_of(input, at),
            state == SCAN_TEMPLATE ? "template literal"
            : state == SCAN_BLOCK_COMMENT ? "block comment" : "string");
    return 0;
}

/* A line comment that reads as a directive must be one, exactly, on a line
   of its own: `// #if TEST_PROBES` or a directive after code would
   otherwise pass as an ordinary comment and its region would ship. `used`
   is the compact output so far, so the comment is a line of its own when
   nothing precedes it on its line there. */
static int check_directive_comment(const char *input, size_t length,
                                   size_t at, const char *out, size_t used,
                                   const char *name)
{
    if (!directive_comment_at(input, length, at)) return 1;
    if (used != 0 && out[used - 1] != '\n') {
        fprintf(stderr, "%s:%zu: a test-probe directive must be a line of "
                "its own\n", name, line_of(input, at));
        return 0;
    }
    if (at + 2 < length && input[at + 2] != '#') {
        fprintf(stderr, "%s:%zu: write the directive as " TEST_PROBES_BEGIN
                " or " TEST_PROBES_END ", with no blank after //\n", name,
                line_of(input, at));
        return 0;
    }
    return 1;
}

static int compact_source(const char *input, size_t length, char **output,
                          size_t *output_length, const char *name)
{
    char *out = malloc(length + 1);
    if (out == NULL) return 0;
    size_t used = 0;
    ScanState state = SCAN_CODE;
    int at_line_start = 1;
    int template_depth[TEMPLATE_NESTING_LIMIT];
    size_t template_nesting = 0;
    int brace_depth = 0;
    int regex_in_class = 0;
    for (size_t i = 0; i < length; i++) {
        char c = input[i];
        char next = i + 1 < length ? input[i + 1] : '\0';
        switch (state) {
        case SCAN_CODE:
            if (at_line_start && (c == ' ' || c == '\t')) continue;
            at_line_start = 0;
            if (c == '\n') {
                trim_trailing_blanks(out, &used);
                out[used++] = c;
                at_line_start = 1;
                continue;
            }
            if (c == '/' && next == '/') {
                if (!check_directive_comment(input, length, i, out, used,
                                             name)) {
                    free(out);
                    return 0;
                }
                state = SCAN_LINE_COMMENT;
                i++;
                continue;
            }
            if (c == '/' && next == '*') {
                state = SCAN_BLOCK_COMMENT;
                i++;
                continue;
            }
            if (c == '\'') state = SCAN_SINGLE_QUOTE;
            else if (c == '"') state = SCAN_DOUBLE_QUOTE;
            else if (c == '`') state = SCAN_TEMPLATE;
            else if (c == '/' && regex_allowed_after(out, used)) {
                state = SCAN_REGEX;
                regex_in_class = 0;
            } else if (c == '{') brace_depth++;
            else if (c == '}') {
                if (template_nesting != 0
                    && brace_depth == template_depth[template_nesting - 1]) {
                    template_nesting--;
                    state = SCAN_TEMPLATE;
                } else if (brace_depth > 0) brace_depth--;
            }
            out[used++] = c;
            continue;
        case SCAN_LINE_COMMENT:
            if (c == '\n') {
                trim_trailing_blanks(out, &used);
                out[used++] = c;
                at_line_start = 1;
                state = SCAN_CODE;
            }
            continue;
        case SCAN_BLOCK_COMMENT:
            if (c == '\n') {
                out[used++] = c;
                if (!refuse_directive_inside(input, length, i + 1, state,
                                             name)) {
                    free(out);
                    return 0;
                }
            } else if (c == '*' && next == '/') {
                state = SCAN_CODE;
                i++;
            }
            continue;
        case SCAN_SINGLE_QUOTE:
        case SCAN_DOUBLE_QUOTE:
            out[used++] = c;
            if (c == '\\' && i + 1 < length) {
                out[used++] = input[++i];
                if (input[i] == '\n'
                    && !refuse_directive_inside(input, length, i + 1, state,
                                                name)) {
                    free(out);
                    return 0;
                }
            } else if ((state == SCAN_SINGLE_QUOTE && c == '\'')
                       || (state == SCAN_DOUBLE_QUOTE && c == '"')) {
                state = SCAN_CODE;
            }
            continue;
        case SCAN_TEMPLATE:
            out[used++] = c;
            if ((c == '\n' || (c == '\\' && next == '\n'))
                && !refuse_directive_inside(input, length,
                                            i + 1 + (c == '\\'), state,
                                            name)) {
                free(out);
                return 0;
            }
            if (c == '\\' && i + 1 < length) {
                out[used++] = input[++i];
            } else if (c == '`') {
                state = SCAN_CODE;
            } else if (c == '$' && next == '{') {
                if (template_nesting == TEMPLATE_NESTING_LIMIT) {
                    fprintf(stderr, "%s: template literal nesting exceeds %d\n",
                            name, TEMPLATE_NESTING_LIMIT);
                    free(out);
                    return 0;
                }
                out[used++] = input[++i];
                template_depth[template_nesting++] = brace_depth;
                state = SCAN_CODE;
            }
            continue;
        case SCAN_REGEX:
            out[used++] = c;
            if (c == '\\' && i + 1 < length) {
                out[used++] = input[++i];
            } else if (c == '[') regex_in_class = 1;
            else if (c == ']') regex_in_class = 0;
            else if (c == '/' && !regex_in_class) {
                while (i + 1 < length
                       && is_identifier_byte((unsigned char) input[i + 1]))
                    out[used++] = input[++i];
                state = SCAN_CODE;
            } else if (c == '\n') {
                fprintf(stderr, "%s: unterminated regular expression\n", name);
                free(out);
                return 0;
            }
            continue;
        }
    }
    if (state != SCAN_CODE && state != SCAN_LINE_COMMENT) {
        fprintf(stderr, "%s: source ends inside a literal or comment\n", name);
        free(out);
        return 0;
    }
    trim_trailing_blanks(out, &used);
    out[used] = '\0';
    *output = out;
    *output_length = used;
    return 1;
}

/*
 * The shipping PSP build's copy of an authored source: every line from a
 * `//#if TEST_PROBES` line to its `//#endif` line, both included, becomes
 * an empty line. The directives are ordinary line comments, so the authored
 * file is itself the host and validation program; only the generator reads
 * them. Each directive is a line of its own, regions do not nest, and no
 * other `//#` line is accepted (compact_source refuses the near misses: a
 * blank after `//`, a directive after code, or one inside a literal or
 * comment). Newlines are kept, so the two copies have the same lines and
 * line numbers. `regions` counts the regions found. `region_text`, when
 * not NULL, receives the inverse: the lines inside the regions, the
 * directives and every other line blank (check_region_bindings).
 */
static int line_is(const char *line, size_t length, const char *directive)
{
    while (length > 0 && (*line == ' ' || *line == '\t')) {
        line++;
        length--;
    }
    while (length > 0 && (line[length - 1] == ' ' || line[length - 1] == '\t'
                          || line[length - 1] == '\r'))
        length--;
    if (directive == NULL)
        return length >= 3 && memcmp(line, "//#", 3) == 0;
    return length == strlen(directive) && memcmp(line, directive, length) == 0;
}

static int strip_test_probes(const char *input, size_t length, char **output,
                             size_t *output_length, size_t *regions,
                             char **region_text, const char *name)
{
    char *out = malloc(length + 1);
    char *inverse = region_text == NULL ? NULL : malloc(length + 1);
    if (out == NULL || (region_text != NULL && inverse == NULL)) {
        free(out);
        free(inverse);
        return 0;
    }
    size_t used = 0, inverse_used = 0, line_number = 0, opened_at = 0;
    int inside = 0, ok = 1;
    *regions = 0;
    for (size_t start = 0; ok && start < length;) {
        const char *newline = memchr(input + start, '\n', length - start);
        size_t end = newline == NULL ? length : (size_t) (newline - input);
        const char *line = input + start;
        size_t line_length = end - start;
        line_number++;
        int begin = line_is(line, line_length, TEST_PROBES_BEGIN);
        int finish = line_is(line, line_length, TEST_PROBES_END);
        if (!begin && !finish && line_is(line, line_length, NULL)) {
            fprintf(stderr, "%s:%zu: unknown directive (only " TEST_PROBES_BEGIN
                    " and " TEST_PROBES_END ")\n", name, line_number);
            ok = 0;
        } else if (begin && inside) {
            fprintf(stderr, "%s:%zu: test-probe regions do not nest (open "
                    "since line %zu)\n", name, line_number, opened_at);
            ok = 0;
        } else if (finish && !inside) {
            fprintf(stderr, "%s:%zu: " TEST_PROBES_END " without "
                    TEST_PROBES_BEGIN "\n", name, line_number);
            ok = 0;
        }
        if (!ok) break;
        if (begin) {
            inside = 1;
            opened_at = line_number;
            (*regions)++;
        }
        if (!inside) {
            memcpy(out + used, line, line_length);
            used += line_length;
        } else if (inverse != NULL && !begin && !finish) {
            memcpy(inverse + inverse_used, line, line_length);
            inverse_used += line_length;
        }
        if (finish) inside = 0;
        if (newline != NULL) {
            out[used++] = '\n';
            if (inverse != NULL) inverse[inverse_used++] = '\n';
        }
        start = end + (newline != NULL);
    }
    if (ok && inside) {
        fprintf(stderr, "%s:%zu: " TEST_PROBES_BEGIN " is never closed\n",
                name, opened_at);
        ok = 0;
    }
    if (!ok) {
        free(out);
        free(inverse);
        return 0;
    }
    out[used] = '\0';
    *output = out;
    *output_length = used;
    if (inverse != NULL) {
        inverse[inverse_used] = '\0';
        *region_text = inverse;
    }
    return 1;
}

/* Names the shipping copy must not contain: test-only state whose every
   reader and writer belongs in a test-probe region. `testprobes` matches
   in any case and anywhere (the flag and every module's alias of it); the
   others (bootstrap/shipping_forbidden_names.def) match as whole
   identifiers, in strings too, as written. */
static const char *const shipping_forbidden_names[] = {
#define SHIPPING_FORBIDDEN_NAME(name, module) name,
#include "bootstrap/shipping_forbidden_names.def"
#undef SHIPPING_FORBIDDEN_NAME
};

/* The first test-only name `text` still holds, or NULL. */
static const char *shipping_residual_name(const char *text, size_t length)
{
    static const char needle[] = "testprobes";
    const size_t needle_length = sizeof(needle) - 1;
    for (size_t i = 0; i + needle_length <= length; i++) {
        size_t k = 0;
        while (k < needle_length) {
            char c = text[i + k];
            if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
            if (c != needle[k]) break;
            k++;
        }
        if (k == needle_length) return "testProbes";
    }
    for (size_t n = 0; n < sizeof(shipping_forbidden_names)
                               / sizeof(shipping_forbidden_names[0]); n++) {
        const char *name = shipping_forbidden_names[n];
        size_t name_length = strlen(name);
        for (size_t i = 0; i + name_length <= length; i++) {
            if (memcmp(text + i, name, name_length) == 0
                && (i == 0 || !is_identifier_byte((unsigned char) text[i - 1]))
                && (i + name_length == length
                    || !is_identifier_byte(
                        (unsigned char) text[i + name_length])))
                return name;
        }
    }
    return NULL;
}

/* Compile one text without debug information and return its bytecode so two
   texts can be compared for program identity. */
static uint8_t *compile_for_identity(JSContext *context, const char *source,
                                     size_t length, const char *name,
                                     size_t *bytecode_length)
{
    JSValue function = JS_Eval(
        context, source, length, name,
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(function)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "could not compile %s%s%s\n", name,
                message == NULL ? "" : ": ",
                message == NULL ? "" : message);
        if (message != NULL) JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        return NULL;
    }
    uint8_t *bytecode = JS_WriteObject(
        context, bytecode_length, function, JS_WRITE_OBJ_BYTECODE);
    JS_FreeValue(context, function);
    return bytecode;
}

static int verify_compaction(const char *authored, size_t authored_length,
                             const char *compact, size_t compact_length,
                             const char *name)
{
    JSRuntime *runtime = JS_NewRuntime();
    if (runtime == NULL) return 0;
    JS_SetStripInfo(runtime, JS_STRIP_SOURCE | JS_STRIP_DEBUG);
    JSContext *context = JS_NewContext(runtime);
    int equal = 0;
    if (context != NULL) {
        size_t original_length = 0, compacted_length = 0;
        uint8_t *original = compile_for_identity(
            context, authored, authored_length, name, &original_length);
        uint8_t *compacted = original == NULL ? NULL : compile_for_identity(
            context, compact, compact_length, name, &compacted_length);
        equal = original != NULL && compacted != NULL
            && original_length == compacted_length
            && memcmp(original, compacted, original_length) == 0;
        if (original != NULL) js_free(context, original);
        if (compacted != NULL) js_free(context, compacted);
        JS_FreeContext(context);
    }
    JS_FreeRuntime(runtime);
    if (!equal) {
        fprintf(stderr,
                "compact %s diverges from the authored program; the scanner "
                "mis-read a literal or comment\n", name);
    }
    return equal;
}

/*
 * Region-only bindings (check_region_bindings).
 *
 * A binding declared only inside test-probe regions and used outside them
 * compiles in both copies, but the shipping copy then reads a global of
 * that name and throws a ReferenceError (or reads a page's global) on that
 * path, which only the shipping EBOOT runs. The check works in two steps:
 *
 * 1. A token scan of the region lines lists the names they may bind: after
 *    var/let/const (destructuring included), function and class names,
 *    parameters (function, method, arrow and catch), and any name followed
 *    by `=` or standing alone in a declarator list the region continues.
 *    The list over-approximates; a name in it costs a compile, not a
 *    refusal.
 * 2. QuickJS decides which of those names each copy reads as a free
 *    variable. A copy is compiled inside `(function(){var NAMES;return
 *    function(){ COPY };})` and compared with the same wrapper declaring
 *    as many fresh names: with debug information stripped, uncaptured
 *    variable names are not serialized, so the two bytecodes are equal
 *    exactly when the copy captures none of NAMES, that is, reads none of
 *    them as a free variable. Groups are tested at once and split only
 *    when they differ.
 *
 * A name the shipping copy reads as a free variable while the full copy
 * binds it everywhere is refused. Not covered: a region binding that
 * shadows an outer one of the same name (the shipping copy then reads the
 * outer binding), and global properties a region assigns. The shipping
 * realm test (tests/test_bootstrap_shipping_realm.c) runs the shipping
 * copy for those.
 */
typedef enum { TOKEN_IDENTIFIER, TOKEN_PUNCTUATOR, TOKEN_LITERAL } TokenKind;

typedef struct {
    TokenKind kind;
    size_t at;
    size_t length;
} Token;

typedef struct {
    Token *items;
    size_t count;
    size_t capacity;
} TokenList;

static int token_push(TokenList *list, TokenKind kind, size_t at,
                      size_t length)
{
    if (list->count == list->capacity) {
        size_t grown = list->capacity ? list->capacity * 2 : 1024;
        Token *next = realloc(list->items, grown * sizeof(*next));
        if (next == NULL) return 0;
        list->items = next;
        list->capacity = grown;
    }
    list->items[list->count++] = (Token) {kind, at, length};
    return 1;
}

static int token_is(const char *text, const TokenList *list, size_t k,
                    const char *word)
{
    return k < list->count && list->items[k].length == strlen(word)
        && memcmp(text + list->items[k].at, word, list->items[k].length) == 0;
}

static int token_regex_allowed(const char *text, const TokenList *list)
{
    if (list->count == 0) return 1;
    const Token *last = &list->items[list->count - 1];
    if (last->kind == TOKEN_LITERAL) return 0;
    if (last->kind == TOKEN_IDENTIFIER) {
        static const char *const keywords[] = {
            "return", "typeof", "case", "do", "else", "in", "of", "new",
            "delete", "void", "throw", "instanceof", "yield", "await"
        };
        for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++)
            if (token_is(text, list, list->count - 1, keywords[i])) return 1;
        return 0;
    }
    return !(last->length == 1
             && (text[last->at] == ')' || text[last->at] == ']'
                 || text[last->at] == '}'));
}

/* Tokens of comment-free text (compact_source output). */
static int tokenize(const char *text, size_t length, TokenList *list,
                    const char *name)
{
    static const char *const punctuators[] = {
        ">>>=", "...", "===", "!==", "**=", "<<=", ">>=", ">>>", "&&=",
        "||=", "?\?=", "=>", "==", "!=", "<=", ">=", "&&", "||", "??", "?.",
        "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "**",
        "<<", ">>"
    };
    int template_depth[TEMPLATE_NESTING_LIMIT];
    size_t nesting = 0, i = 0;
    int braces = 0, in_template = 0;
    while (i < length) {
        size_t start = i;
        if (in_template) {
            in_template = 0;
            while (i < length) {
                if (text[i] == '\\') {
                    i += 2;
                } else if (text[i] == '`') {
                    i++;
                    break;
                } else if (text[i] == '$' && i + 1 < length
                           && text[i + 1] == '{') {
                    if (nesting == TEMPLATE_NESTING_LIMIT) {
                        fprintf(stderr, "%s: template literal nesting exceeds "
                                "%d\n", name, TEMPLATE_NESTING_LIMIT);
                        return 0;
                    }
                    template_depth[nesting++] = braces;
                    i += 2;
                    break;
                } else {
                    i++;
                }
            }
            if (i > length) i = length;
            if (!token_push(list, TOKEN_LITERAL, start, i - start)) return 0;
            continue;
        }
        unsigned char c = (unsigned char) text[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            i++;
        } else if (is_identifier_byte(c) && !(c >= '0' && c <= '9')) {
            while (i < length && is_identifier_byte((unsigned char) text[i]))
                i++;
            if (!token_push(list, TOKEN_IDENTIFIER, start, i - start))
                return 0;
        } else if ((c >= '0' && c <= '9')
                   || (c == '.' && i + 1 < length && text[i + 1] >= '0'
                       && text[i + 1] <= '9')) {
            int radix = c == '0' && i + 1 < length
                && strchr("xXbBoO", text[i + 1]) != NULL;
            while (i < length && (is_identifier_byte((unsigned char) text[i])
                                  || text[i] == '.')) {
                i++;
                if (!radix && i < length
                    && (text[i - 1] == 'e' || text[i - 1] == 'E')
                    && (text[i] == '+' || text[i] == '-'))
                    i++;
            }
            if (!token_push(list, TOKEN_LITERAL, start, i - start)) return 0;
        } else if (c == '\'' || c == '"') {
            for (i++; i < length && text[i] != (char) c; i++)
                if (text[i] == '\\') i++;
            if (i < length) i++;
            if (!token_push(list, TOKEN_LITERAL, start, i - start)) return 0;
        } else if (c == '`') {
            i++;
            in_template = 1;
        } else if (c == '/' && token_regex_allowed(text, list)) {
            int in_class = 0;
            for (i++; i < length; i++) {
                if (text[i] == '\\') i++;
                else if (text[i] == '[') in_class = 1;
                else if (text[i] == ']') in_class = 0;
                else if (text[i] == '/' && !in_class) break;
                else if (text[i] == '\n') {
                    fprintf(stderr, "%s:%zu: could not scan a test-probe "
                            "region (regular expression)\n", name,
                            line_of(text, start));
                    return 0;
                }
            }
            for (i++; i < length && is_identifier_byte((unsigned char) text[i]);
                 i++) {}
            if (i > length) i = length;
            if (!token_push(list, TOKEN_LITERAL, start, i - start)) return 0;
        } else if (c == '}' && nesting != 0
                   && braces == template_depth[nesting - 1]) {
            nesting--;
            i++;
            in_template = 1;
        } else {
            size_t width = 1;
            for (size_t p = 0; p < sizeof(punctuators) / sizeof(punctuators[0]);
                 p++) {
                size_t n = strlen(punctuators[p]);
                if (n <= length - i && memcmp(text + i, punctuators[p], n) == 0
                    && !(n == 2 && punctuators[p][0] == '?'
                         && punctuators[p][1] == '.' && i + 2 < length
                         && text[i + 2] >= '0' && text[i + 2] <= '9')) {
                    width = n;
                    break;
                }
            }
            if (c == '{') braces++;
            else if (c == '}' && braces > 0) braces--;
            i += width;
            if (!token_push(list, TOKEN_PUNCTUATOR, start, width)) return 0;
        }
    }
    return 1;
}

typedef struct {
    char **names;
    size_t *lines;
    size_t count;
    size_t capacity;
} NameList;

static void name_list_free(NameList *list)
{
    for (size_t i = 0; i < list->count; i++) free(list->names[i]);
    free(list->names);
    free(list->lines);
    memset(list, 0, sizeof(*list));
}

static int is_reserved_word(const char *text, size_t length)
{
    /* The probe's surrounding var declaration is in a plain script. Do
       not exclude contextual words (get, set, async, of, await, etc.) or
       ordinary globals that an authored region can shadow (undefined). */
    static const char *const words[] = {
        "break", "case", "catch", "class", "const", "continue", "debugger",
        "default", "delete", "do", "else", "enum", "export", "extends",
        "false", "finally", "for", "function", "if", "import", "in",
        "instanceof", "new", "null", "return", "super", "switch", "this",
        "throw", "true", "try", "typeof", "var", "void", "while", "with",
        /* The wrapper functions give arguments its own implicit binding,
           and probing eval can change whether the compiler emits direct eval. */
        "arguments", "eval"
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
        if (strlen(words[i]) == length && memcmp(words[i], text, length) == 0)
            return 1;
    return 0;
}

static int name_list_add(NameList *list, const char *text, const Token *token,
                         size_t line)
{
    if (token->kind != TOKEN_IDENTIFIER
        || is_reserved_word(text + token->at, token->length))
        return 1;
    for (size_t i = 0; i < list->count; i++)
        if (strlen(list->names[i]) == token->length
            && memcmp(list->names[i], text + token->at, token->length) == 0)
            return 1;
    if (list->count == list->capacity) {
        size_t grown = list->capacity ? list->capacity * 2 : 64;
        char **names = realloc(list->names, grown * sizeof(*names));
        if (names == NULL) return 0;
        list->names = names;
        size_t *lines = realloc(list->lines, grown * sizeof(*lines));
        if (lines == NULL) return 0;
        list->lines = lines;
        list->capacity = grown;
    }
    char *copy = malloc(token->length + 1);
    if (copy == NULL) return 0;
    memcpy(copy, text + token->at, token->length);
    copy[token->length] = '\0';
    list->names[list->count] = copy;
    list->lines[list->count++] = line;
    return 1;
}

static int token_opens(const char *text, const Token *token)
{
    return token->kind == TOKEN_PUNCTUATOR && token->length == 1
        && strchr("([{", text[token->at]) != NULL;
}

static int token_closes(const char *text, const Token *token)
{
    return token->kind == TOKEN_PUNCTUATOR && token->length == 1
        && strchr(")]}", text[token->at]) != NULL;
}

/* The index of the bracket that closes the one at `open`, or `count`. */
static size_t token_match(const char *text, const TokenList *list,
                          size_t open)
{
    size_t depth = 0;
    for (size_t k = open; k < list->count; k++) {
        if (token_opens(text, &list->items[k])) depth++;
        else if (token_closes(text, &list->items[k]) && --depth == 0)
            return k;
    }
    return list->count;
}

static int token_is_member(const char *text, const TokenList *list, size_t k)
{
    return k > 0 && (token_is(text, list, k - 1, ".")
                     || token_is(text, list, k - 1, "?."));
}

/* Every identifier in the brackets at `open`, the brackets included. */
static int add_group(NameList *names, const char *text, const TokenList *list,
                     size_t open)
{
    size_t close = token_match(text, list, open);
    for (size_t k = open + 1; k < close; k++)
        if (!token_is_member(text, list, k)
            && !name_list_add(names, text, &list->items[k],
                              line_of(text, list->items[k].at)))
            return 0;
    return 1;
}

/* The bindings of a declarator list starting at token `k`. */
static int add_declarators(NameList *names, const char *text,
                           const TokenList *list, size_t k)
{
    while (k < list->count) {
        const Token *token = &list->items[k];
        if (token->kind == TOKEN_IDENTIFIER) {
            /* A following `of` ends a for-of declarator, but `of` in
               this binding position can itself be the variable name. */
            if (!name_list_add(names, text, token, line_of(text, token->at)))
                return 0;
            k++;
        } else if (token_is(text, list, k, "{") || token_is(text, list, k, "[")) {
            if (!add_group(names, text, list, k)) return 0;
            k = token_match(text, list, k) + 1;
        } else {
            return 1;
        }
        if (token_is(text, list, k, "=")) {
            size_t depth = 0;
            for (k++; k < list->count; k++) {
                const Token *at = &list->items[k];
                if (token_opens(text, at)) depth++;
                else if (token_closes(text, at)) {
                    if (depth == 0) return 1;
                    depth--;
                } else if (depth == 0 && (token_is(text, list, k, ",")
                                          || token_is(text, list, k, ";")))
                    break;
            }
        }
        if (!token_is(text, list, k, ",")) return 1;
        k++;
    }
    return 1;
}

/* The names the region lines in `regions` (compact text) may bind. */
static int collect_region_bindings(const char *regions, size_t length,
                                   NameList *names, const char *name)
{
    TokenList list = {0};
    int ok = tokenize(regions, length, &list, name);
    size_t *depth = ok ? calloc(list.count + 1, sizeof(*depth)) : NULL;
    ok = ok && depth != NULL;
    for (size_t k = 0; ok && k < list.count; k++) {
        depth[k + 1] = depth[k];
        if (token_opens(regions, &list.items[k])) depth[k + 1]++;
        else if (token_closes(regions, &list.items[k]) && depth[k + 1] > 0)
            depth[k + 1]--;
    }
    static const char *const not_methods[] = {
        "if", "for", "while", "switch", "with", "catch", "function",
        "return", "typeof", "await", "yield", "new", "delete", "void", "in",
        "of", "instanceof", "case", "do", "else", "throw"
    };
    for (size_t k = 0; ok && k < list.count; k++) {
        const Token *token = &list.items[k];
        size_t line = line_of(regions, token->at);
        if (token_is(regions, &list, k, ")")
            && token_is(regions, &list, k + 1, "=>")) {
            size_t level = 0, open = k;
            for (size_t back = k + 1; back-- > 0;) {
                if (token_closes(regions, &list.items[back])) level++;
                else if (token_opens(regions, &list.items[back])
                         && --level == 0) {
                    open = back;
                    break;
                }
            }
            ok = add_group(names, regions, &list, open);
            continue;
        }
        if (token->kind != TOKEN_IDENTIFIER
            || token_is_member(regions, &list, k))
            continue;
        if (token_is(regions, &list, k, "var")
            || token_is(regions, &list, k, "let")
            || token_is(regions, &list, k, "const")) {
            ok = add_declarators(names, regions, &list, k + 1);
        } else if (token_is(regions, &list, k, "function")) {
            size_t at = k + 1;
            if (token_is(regions, &list, at, "*")) at++;
            if (at < list.count && list.items[at].kind == TOKEN_IDENTIFIER) {
                ok = name_list_add(names, regions, &list.items[at], line);
                at++;
            }
            if (ok && token_is(regions, &list, at, "("))
                ok = add_group(names, regions, &list, at);
        } else if (token_is(regions, &list, k, "class")) {
            if (k + 1 < list.count
                && !token_is(regions, &list, k + 1, "extends"))
                ok = name_list_add(names, regions, &list.items[k + 1], line);
        } else if (token_is(regions, &list, k, "catch")) {
            if (token_is(regions, &list, k + 1, "("))
                ok = add_group(names, regions, &list, k + 1);
        } else if (token_is(regions, &list, k + 1, "=>")
                   || token_is(regions, &list, k + 1, "=")) {
            ok = name_list_add(names, regions, token, line);
        } else if ((k == 0 || token_is(regions, &list, k - 1, ","))
                   && depth[k] == 0
                   && (k + 1 == list.count
                       || token_is(regions, &list, k + 1, ",")
                       || token_is(regions, &list, k + 1, ";"))) {
            /* A declarator list the region continues. */
            ok = name_list_add(names, regions, token, line);
        } else if (token_is(regions, &list, k + 1, "(")) {
            int method = 1;
            for (size_t w = 0; w < sizeof(not_methods) / sizeof(not_methods[0]);
                 w++)
                if (token_is(regions, &list, k, not_methods[w])) method = 0;
            size_t close = token_match(regions, &list, k + 1);
            if (method && token_is(regions, &list, close + 1, "{"))
                ok = add_group(names, regions, &list, k + 1);
        }
    }
    free(depth);
    free(list.items);
    if (!ok) fprintf(stderr, "%s: could not scan its test-probe regions\n",
                     name);
    return ok;
}

/* One copy's text and the bytecodes of its fresh-name wrappers, by count
   (see the comment above TokenKind). */
typedef struct {
    JSContext *context;
    const char *text;
    size_t length;
    const char *name;
    uint8_t **fresh;
    size_t *fresh_lengths;
    size_t fresh_capacity;
} FreeProbe;

#define FREE_PROBE_FRESH "$tilefinchUnbound"

static uint8_t *free_probe_compile(FreeProbe *probe, char *const *names,
                                   size_t count, size_t *length)
{
    size_t capacity = probe->length + 64;
    for (size_t i = 0; i < count; i++)
        capacity += (names != NULL ? strlen(names[i])
                                   : sizeof(FREE_PROBE_FRESH) + 20) + 1;
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t used = (size_t) snprintf(source, capacity, "(function(){var ");
    for (size_t i = 0; i < count; i++) {
        used += names != NULL
            ? (size_t) snprintf(source + used, capacity - used, "%s%s",
                                i ? "," : "", names[i])
            : (size_t) snprintf(source + used, capacity - used, "%s%s%zu",
                                i ? "," : "", FREE_PROBE_FRESH, i);
    }
    used += (size_t) snprintf(source + used, capacity - used,
                              ";return function(){\n");
    memcpy(source + used, probe->text, probe->length);
    used += probe->length;
    used += (size_t) snprintf(source + used, capacity - used, "\n};})");
    uint8_t *bytecode = compile_for_identity(probe->context, source, used,
                                             probe->name, length);
    free(source);
    return bytecode;
}

/* 1 when the copy reads any of `names` as a free variable, 0 when none,
   -1 on failure. */
static int free_probe_any(FreeProbe *probe, char *const *names, size_t count)
{
    if (count >= probe->fresh_capacity) {
        size_t grown = count + 1;
        uint8_t **fresh = realloc(probe->fresh, grown * sizeof(*fresh));
        if (fresh == NULL) return -1;
        probe->fresh = fresh;
        size_t *lengths = realloc(probe->fresh_lengths,
                                  grown * sizeof(*lengths));
        if (lengths == NULL) return -1;
        probe->fresh_lengths = lengths;
        for (size_t i = probe->fresh_capacity; i < grown; i++) {
            probe->fresh[i] = NULL;
            probe->fresh_lengths[i] = 0;
        }
        probe->fresh_capacity = grown;
    }
    if (probe->fresh[count] == NULL) {
        probe->fresh[count] = free_probe_compile(
            probe, NULL, count, &probe->fresh_lengths[count]);
        if (probe->fresh[count] == NULL) return -1;
    }
    size_t length = 0;
    uint8_t *bytecode = free_probe_compile(probe, names, count, &length);
    if (bytecode == NULL) return -1;
    int differs = length != probe->fresh_lengths[count]
        || memcmp(bytecode, probe->fresh[count], length) != 0;
    js_free(probe->context, bytecode);
    return differs;
}

/* Marks in `free_names` each of `names` the copy reads as a free
   variable. */
static int free_probe_find(FreeProbe *probe, char *const *names, size_t count,
                           unsigned char *free_names)
{
    if (count == 0) return 1;
    int any = free_probe_any(probe, names, count);
    if (any <= 0) return any == 0;
    if (count == 1) {
        free_names[0] = 1;
        return 1;
    }
    size_t half = count / 2;
    return free_probe_find(probe, names, half, free_names)
        && free_probe_find(probe, names + half, count - half,
                           free_names + half);
}

static void free_probe_free(FreeProbe *probe)
{
    for (size_t i = 0; i < probe->fresh_capacity; i++)
        if (probe->fresh[i] != NULL) js_free(probe->context, probe->fresh[i]);
    free(probe->fresh);
    free(probe->fresh_lengths);
    probe->fresh = NULL;
    probe->fresh_lengths = NULL;
    probe->fresh_capacity = 0;
}

static int contains(const char *text, size_t length, const char *needle)
{
    size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; i++)
        if (memcmp(text + i, needle, n) == 0) return 1;
    return 0;
}

/* Refuse a binding only test-probe regions declare that the shipping copy
   still reads. `regions` is the authored region text (strip_test_probes). */
static int check_region_bindings(const BootstrapInput *input,
                                 const char *regions, size_t regions_length)
{
    char *compact = NULL;
    size_t compact_length = 0;
    NameList names = {0};
    if (!compact_source(regions, regions_length, &compact, &compact_length,
                        input->file_name)
        || !collect_region_bindings(compact, compact_length, &names,
                                    input->file_name)) {
        free(compact);
        name_list_free(&names);
        return 0;
    }
    free(compact);
    int ok = 1;
    if (contains(input->source, input->source_length, FREE_PROBE_FRESH)
        || contains(input->shipping_source, input->shipping_source_length,
                    FREE_PROBE_FRESH)) {
        fprintf(stderr, "%s: names " FREE_PROBE_FRESH ", which the region "
                "binding check reserves\n", input->file_name);
        ok = 0;
    }
    unsigned char *shipping_free = ok && names.count
        ? calloc(names.count, 1) : NULL;
    if (ok && names.count && shipping_free == NULL) ok = 0;
    JSRuntime *runtime = ok && names.count ? JS_NewRuntime() : NULL;
    JSContext *context = NULL;
    if (runtime != NULL) {
        JS_SetStripInfo(runtime, JS_STRIP_SOURCE | JS_STRIP_DEBUG);
        context = JS_NewContext(runtime);
    }
    if (ok && names.count && context == NULL) {
        fputs("could not create QuickJS generator context\n", stderr);
        ok = 0;
    }
    if (ok && names.count) {
        FreeProbe shipping = {context, input->shipping_source,
                              input->shipping_source_length,
                              input->source_name, NULL, NULL, 0};
        FreeProbe full = {context, input->source, input->source_length,
                          input->source_name, NULL, NULL, 0};
        ok = free_probe_find(&shipping, names.names, names.count,
                             shipping_free);
        for (size_t i = 0; ok && i < names.count; i++) {
            if (!shipping_free[i]) continue;
            int bound_in_full = free_probe_any(&full, &names.names[i], 1);
            if (bound_in_full < 0) {
                ok = 0;
            } else if (bound_in_full == 0) {
                fprintf(stderr,
                        "%s:%zu: '%s' is declared only inside a test-probe "
                        "region, but the shipping copy still uses it; keep "
                        "every use inside a region, or the declaration "
                        "outside (src/bootstrap/README.md)\n",
                        input->file_name, names.lines[i], names.names[i]);
                ok = -1;
            }
        }
        if (ok < 0) ok = 0;
        free_probe_free(&shipping);
        free_probe_free(&full);
    }
    if (context != NULL) JS_FreeContext(context);
    if (runtime != NULL) JS_FreeRuntime(runtime);
    free(shipping_free);
    name_list_free(&names);
    return ok;
}

/* Strip the test-probe regions from the authored text and compact the
   result for the shipping copy, or leave it NULL when there are none. The
   shipping copy must not name the probes or any other test-only state
   (shipping_forbidden_names), and must not read a binding only the
   regions declare (check_region_bindings): a site left outside a region
   would otherwise ship, or read a name whose definition was stripped. */
static int make_shipping_source(BootstrapInput *input)
{
    char *stripped = NULL, *regions_text = NULL;
    size_t stripped_length = 0, regions = 0;
    if (!strip_test_probes(input->original, input->original_length,
                           &stripped, &stripped_length, &regions,
                           &regions_text, input->file_name))
        return 0;
    int ok = 1;
    if (regions != 0) {
        ok = compact_source(stripped, stripped_length,
                            &input->shipping_source,
                            &input->shipping_source_length,
                            input->source_name)
            && verify_compaction(stripped, stripped_length,
                                 input->shipping_source,
                                 input->shipping_source_length,
                                 input->source_name);
    }
    free(stripped);
    const char *shipping = input->shipping_source != NULL
        ? input->shipping_source : input->source;
    size_t shipping_length = input->shipping_source != NULL
        ? input->shipping_source_length : input->source_length;
    const char *residual = ok
        ? shipping_residual_name(shipping, shipping_length) : NULL;
    if (residual != NULL) {
        fprintf(stderr,
                "%s: the shipping copy still names %s; wrap each test-only "
                "site in " TEST_PROBES_BEGIN " ... " TEST_PROBES_END
                " (src/bootstrap/README.md)\n", input->file_name, residual);
        ok = 0;
    }
    if (ok && regions != 0)
        ok = check_region_bindings(input, regions_text,
                                   strlen(regions_text));
    free(regions_text);
    return ok;
}

static int read_source(BootstrapInput *input, const char *source_directory)
{
    char path[PATH_MAX];
    if (!make_path(path, sizeof(path), source_directory, input->file_name)) {
        fprintf(stderr, "bootstrap source path is too long: %s\n",
                input->file_name);
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "could not open %s: %s\n", path, strerror(errno));
        return 0;
    }
    int ok = fseek(file, 0, SEEK_END) == 0;
    long end = ok ? ftell(file) : -1;
    ok = ok && end >= 0 && fseek(file, 0, SEEK_SET) == 0;
    if (!ok || (uintmax_t) end > SIZE_MAX - 1) {
        fprintf(stderr, "could not size %s\n", path);
        fclose(file);
        return 0;
    }
    input->source_length = (size_t) end;
    input->source = malloc(input->source_length + 1);
    ok = input->source != NULL
        && fread(input->source, 1, input->source_length, file)
               == input->source_length
        && !ferror(file);
    if (fclose(file) != 0) ok = 0;
    if (!ok) {
        fprintf(stderr, "could not read %s\n", path);
        free(input->source);
        input->source = NULL;
        input->source_length = 0;
        return 0;
    }
    input->source[input->source_length] = '\0';
    /* Keep the authored text for the identity check and embed the compact
       form. */
    input->original = input->source;
    input->original_length = input->source_length;
    input->source = NULL;
    input->source_length = 0;
    if (!compact_source(input->original, input->original_length,
                        &input->source, &input->source_length,
                        input->file_name)
        || !verify_compaction(input->original, input->original_length,
                              input->source, input->source_length,
                              input->source_name)
        || !make_shipping_source(input)) {
        free(input->original);
        free(input->source);
        free(input->shipping_source);
        input->original = NULL;
        input->source = NULL;
        input->shipping_source = NULL;
        input->original_length = 0;
        input->source_length = 0;
        input->shipping_source_length = 0;
        return 0;
    }
    return 1;
}

static int load_sources(const char *source_directory)
{
    for (size_t i = 0; i < input_count; i++) {
        if (!read_source(&inputs[i], source_directory)) return 0;
    }
    return 1;
}

static void free_sources(void)
{
    for (size_t i = 0; i < input_count; i++) {
        free(inputs[i].source);
        free(inputs[i].original);
        free(inputs[i].shipping_source);
        inputs[i].source = NULL;
        inputs[i].original = NULL;
        inputs[i].shipping_source = NULL;
        inputs[i].source_length = 0;
        inputs[i].original_length = 0;
        inputs[i].shipping_source_length = 0;
    }
}

/* One byte of a C string literal, other than a newline. */
static void emit_c_char(FILE *output, unsigned char byte)
{
    switch (byte) {
    case '\r':
        fputs("\\r", output);
        break;
    case '\t':
        fputs("\\t", output);
        break;
    case '\f':
        fputs("\\f", output);
        break;
    case '\b':
        fputs("\\b", output);
        break;
    case '\\':
        fputs("\\\\", output);
        break;
    case '"':
        fputs("\\\"", output);
        break;
    case '?':
        /* Avoid C trigraph interpretation in older cross-compilers. */
        fputs("\\?", output);
        break;
    default:
        if (byte >= 0x20 && byte <= 0x7e) {
            fputc(byte, output);
        } else {
            fprintf(output, "\\%03o", byte);
        }
        break;
    }
}

static int emit_c_string(FILE *output, const char *source, size_t length)
{
    fputs("    \"", output);
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) source[i];
        if (byte == '\n') fputs("\\n\"\n    \"", output);
        else emit_c_char(output, byte);
    }
    fputs("\"", output);
    return !ferror(output);
}

/* One line of `text` (from `*at`, through its newline) as a C string
   literal on a line of its own; advances `*at`. */
static void emit_c_line(FILE *output, const char *text, size_t length,
                        size_t *at)
{
    fputs("    \"", output);
    while (*at < length) {
        unsigned char byte = (unsigned char) text[(*at)++];
        if (byte == '\n') {
            fputs("\\n", output);
            break;
        }
        emit_c_char(output, byte);
    }
    fputs("\"\n", output);
}

/* The length of the line at `at`, through its newline. */
static size_t line_length_at(const char *text, size_t length, size_t at)
{
    const char *newline = memchr(text + at, '\n', length - at);
    return newline == NULL ? length - at
                           : (size_t) (newline - (text + at)) + 1;
}

/* A module with test-probe regions: its lines in order, each run of lines
   the two copies spell differently under TILEFINCH_BOOTSTRAP_TEST_PROBES
   (see js_runtime_internal.h). Stripping keeps every newline, so the copies
   have the same lines. */
static int emit_c_string_variants(FILE *output, const BootstrapInput *input)
{
    const char *full = input->source, *shipping = input->shipping_source;
    size_t full_length = input->source_length,
           shipping_length = input->shipping_source_length;
    size_t full_at = 0, shipping_at = 0;
    while (full_at < full_length || shipping_at < shipping_length) {
        /* The lines from here up to the next line both copies share. */
        size_t full_end = full_at, shipping_end = shipping_at;
        while (full_end < full_length && shipping_end < shipping_length) {
            size_t full_line = line_length_at(full, full_length, full_end);
            size_t shipping_line =
                line_length_at(shipping, shipping_length, shipping_end);
            if (full_line == shipping_line
                && memcmp(full + full_end, shipping + shipping_end,
                          full_line) == 0)
                break;
            full_end += full_line;
            shipping_end += shipping_line;
        }
        if ((full_end == full_length) != (shipping_end == shipping_length)) {
            fprintf(stderr, "%s: the shipping copy has other lines than the "
                    "authored one\n", input->file_name);
            return 0;
        }
        if (full_end != full_at) {
            fputs("#ifdef TILEFINCH_BOOTSTRAP_TEST_PROBES\n", output);
            while (full_at < full_end)
                emit_c_line(output, full, full_length, &full_at);
            fputs("#else\n", output);
            while (shipping_at < shipping_end)
                emit_c_line(output, shipping, shipping_length, &shipping_at);
            fputs("#endif\n", output);
            continue;
        }
        shipping_at += line_length_at(shipping, shipping_length, shipping_at);
        emit_c_line(output, full, full_length, &full_at);
    }
    if (full_length == 0) fputs("    \"\"\n", output);
    return !ferror(output);
}

/* The same checked-in files serve every target. Exclude optional programs
   in both forms even on linkers that retain entire data sections. */
static int begin_optional_module(FILE *output, const BootstrapInput *input)
{
    if (!strcmp(input->source_symbol, "browser_bootstrap_touch"))
        fputs("#ifdef TILEFINCH_MULTITOUCH\n", output);
    else if (!strcmp(input->source_symbol, "browser_bootstrap_drag"))
        fputs("#ifdef TILEFINCH_DRAG_AND_DROP\n", output);
    else if (!strcmp(input->source_symbol, "browser_bootstrap_local"))
        fputs("#ifdef TILEFINCH_LOCAL_PAYLOADS\n", output);
    else if (!strcmp(input->source_symbol, "browser_bootstrap_window_actions"))
        fputs("#ifdef TILEFINCH_WINDOW_ACTIONS\n", output);
    else return 0;
    return 1;
}

static int emit_source_file(FILE *output)
{
    fputs("/* Generated from src/bootstrap/sources.def. Do not edit. */\n"
          "#include \"js_runtime_internal.h\"\n\n", output);
    for (size_t i = 0; i < input_count; i++) {
        const BootstrapInput *input = &inputs[i];
        int guarded = begin_optional_module(output, input);
        fprintf(output, "const char TILEFINCH_BOOTSTRAP_SYMBOL(%s)[] =\n",
                input->source_symbol);
        if (!(input->shipping_source != NULL
                  ? emit_c_string_variants(output, input)
                  : emit_c_string(output, input->source,
                                  input->source_length))) {
            return 0;
        }
        fprintf(output,
                ";\nconst size_t TILEFINCH_BOOTSTRAP_SYMBOL(%s_length) =\n"
                "    sizeof(TILEFINCH_BOOTSTRAP_SYMBOL(%s)) - 1;\n"
                "_Static_assert(sizeof(TILEFINCH_BOOTSTRAP_SYMBOL(%s)) - 1 <= "
                "SCRIPT_BOOTSTRAP_STRICT_MAXIMUM_HOST_COMPILE_BYTES,\n"
                "               \"%s exceeds strict PSP bootstrap source "
                "ceiling\");\n",
                input->source_symbol, input->source_symbol,
                input->source_symbol, input->source_symbol);
        if (guarded) fputs("#endif\n", output);
        if (i + 1 != input_count) fputc('\n', output);
    }
    return !ferror(output);
}

/* The two copies of the bootstrap the generated files hold: the authored
   program, which host and validation builds embed, and the shipping PSP
   build's, without its test-probe regions (strip_test_probes). The
   generated files choose with TILEFINCH_BOOTSTRAP_TEST_PROBES
   (js_runtime_internal.h). */
typedef enum {
    COPY_FULL,
    COPY_SHIPPING,
    COPY_COUNT
} BootstrapCopy;

static const char *copy_source(const BootstrapInput *input, BootstrapCopy copy,
                               size_t *length)
{
    if (copy == COPY_SHIPPING && input->shipping_source != NULL) {
        *length = input->shipping_source_length;
        return input->shipping_source;
    }
    *length = input->source_length;
    return input->source;
}

/* Compile one module's copy and serialize it with `flags`. */
static uint8_t *compile_bytecode(JSContext *context,
                                 const BootstrapInput *input,
                                 BootstrapCopy copy, int flags,
                                 size_t *bytecode_length)
{
    size_t length = 0;
    const char *source = copy_source(input, copy, &length);
    JSValue function = JS_Eval(
        context, source, length, input->source_name,
        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(function)) {
        JSValue exception = JS_GetException(context);
        const char *message = JS_ToCString(context, exception);
        fprintf(stderr, "could not compile %s%s%s%s\n", input->source_name,
                copy == COPY_SHIPPING ? " (shipping copy)" : "",
                message == NULL ? "" : ": ",
                message == NULL ? "" : message);
        if (message != NULL) JS_FreeCString(context, message);
        JS_FreeValue(context, exception);
        return NULL;
    }
    uint8_t *bytecode = JS_WriteObject(
        context, bytecode_length, function, flags);
    JS_FreeValue(context, function);
    return bytecode;
}

static int put_leb128(unsigned char **buffer, size_t *length,
                      size_t *capacity, uint32_t value)
{
    do {
        if (*length == *capacity) {
            size_t grown = *capacity ? *capacity * 2 : 4096;
            unsigned char *next = realloc(*buffer, grown);
            if (next == NULL) return 0;
            *buffer = next;
            *capacity = grown;
        }
        unsigned char byte = value & 0x7f;
        value >>= 7;
        (*buffer)[(*length)++] = (unsigned char) (byte | (value ? 0x80 : 0));
    } while (value);
    return 1;
}

static int read_leb128(const uint8_t **at, const uint8_t *end,
                       uint32_t *value)
{
    uint32_t result = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        if (*at >= end) return 0;
        uint8_t byte = *(*at)++;
        result |= (uint32_t) (byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            *value = result;
            return 1;
        }
    }
    return 0;
}

/* Atoms in the bytecode string encoding, once each, in first-use order. */
typedef struct {
    unsigned char *records;
    size_t length;
    size_t capacity;
    size_t *offsets;
    size_t offsets_capacity;
    uint32_t count;
} AtomList;

static size_t atom_record_length(const AtomList *list, uint32_t k)
{
    size_t stop = k + 1 < list->count ? list->offsets[k + 1] : list->length;
    return stop - list->offsets[k];
}

static int atom_list_has(const AtomList *list, const unsigned char *record,
                         size_t length)
{
    for (uint32_t k = 0; k < list->count; k++) {
        if (atom_record_length(list, k) == length
            && memcmp(list->records + list->offsets[k], record, length) == 0)
            return 1;
    }
    return 0;
}

static int atom_list_add(AtomList *list, const unsigned char *record,
                         size_t length)
{
    if (list->count == list->offsets_capacity) {
        size_t grown = list->offsets_capacity ? list->offsets_capacity * 2
                                              : 1024;
        size_t *next = realloc(list->offsets, grown * sizeof(*next));
        if (next == NULL) return 0;
        list->offsets = next;
        list->offsets_capacity = grown;
    }
    if (list->length + length > list->capacity) {
        size_t grown = list->capacity ? list->capacity : 65536;
        while (grown < list->length + length) grown *= 2;
        unsigned char *next = realloc(list->records, grown);
        if (next == NULL) return 0;
        list->records = next;
        list->capacity = grown;
    }
    list->offsets[list->count++] = list->length;
    memcpy(list->records + list->length, record, length);
    list->length += length;
    return 1;
}

static void atom_list_free(AtomList *list)
{
    free(list->records);
    free(list->offsets);
    memset(list, 0, sizeof(*list));
}

static void set_strip_info(JSRuntime *runtime)
{
    /* The authored source is embedded separately for the checked fallback
       path, so it is not duplicated inside every bytecode object. Line
       tables and local-variable names are stripped as well: QuickJS copies
       both out of ROM into the realm heap on restore, and keeping them cost
       about 217 KiB of resident bootstrap heap on the 5 MiB device realm
       (measured 2026-09). Bootstrap exceptions still name the module and the
       function; for line numbers, run the host with
       TILEFINCH_DISABLE_BOOTSTRAP_BYTECODE=1, which compiles the embedded
       source with full debug information. A device profiling build can keep
       the line tables instead (TILEFINCH_BOOTSTRAP_KEEP_LINES=1 while
       regenerating; never commit that output). */
    JS_SetStripInfo(runtime,
                    getenv("TILEFINCH_BOOTSTRAP_KEEP_LINES") != NULL
                        ? JS_STRIP_SOURCE
                        : JS_STRIP_SOURCE | JS_STRIP_DEBUG);
}

/* Every atom one copy of the pinned modules' ordinary serializations
   lists, once each, in first-use order. A serialization opens with its
   version byte, the atom count and each atom in the bytecode string
   encoding; the pinned table reuses that encoding (JS_PinAtomTable). */
static int collect_pinned_atoms(BootstrapCopy copy, AtomList *list)
{
    JSRuntime *runtime = JS_NewRuntime();
    if (runtime != NULL) set_strip_info(runtime);
    JSContext *context = runtime == NULL ? NULL : JS_NewContext(runtime);
    if (context == NULL) {
        if (runtime != NULL) JS_FreeRuntime(runtime);
        fputs("could not create QuickJS generator context\n", stderr);
        return 0;
    }
    int ok = 1;
    for (size_t i = 0; ok && i < input_count; i++) {
        if (inputs[i].bytecode_symbol == NULL || !pinned_source(&inputs[i]))
            continue;
        size_t length = 0;
        uint8_t *bytecode = compile_bytecode(
            context, &inputs[i], copy, JS_WRITE_OBJ_BYTECODE, &length);
        if (bytecode == NULL) {
            ok = 0;
            break;
        }
        const uint8_t *at = bytecode + 1, *end = bytecode + length;
        uint32_t atoms = 0;
        ok = length > 0 && read_leb128(&at, end, &atoms);
        for (uint32_t a = 0; ok && a < atoms; a++) {
            const uint8_t *record = at;
            uint32_t header = 0;
            ok = read_leb128(&at, end, &header)
                && (size_t) (end - at) >= ((size_t) (header >> 1)
                                           << (header & 1));
            if (!ok) break;
            at += (size_t) (header >> 1) << (header & 1);
            size_t record_length = (size_t) (at - record);
            if (!atom_list_has(list, record, record_length))
                ok = atom_list_add(list, record, record_length);
        }
        js_free(context, bytecode);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    ok = ok && list->count != 0;
    if (!ok) fputs("could not collect the bootstrap atom table\n", stderr);
    return ok;
}

/* The atoms the BOOTSTRAP_PINNED_ATOMS modules name, pinned at JS_ATOM_END
   and up in the generator's runtimes and in every page runtime
   (JS_PinAtomTable), so that those modules carry no atom table of their
   own: QuickJS can then run their read-only bytecode in place instead of
   copying each function's code into the realm heap to relocate its atoms.

   The full copy's table holds every atom its pinned modules name. The
   shipping copy's holds a placeholder (an atom no source names) in place of
   each atom only the stripped test-probe regions named, so every other
   atom keeps its index and the table its length: a module the regions do
   not touch then serializes to the same bytes in both copies but for the
   table hash in its header. Built by build_pinned_tables(). */
static AtomList pinned_atoms;
static unsigned char *atom_placeholders;
static unsigned char *pinned_tables[COPY_COUNT];
static size_t pinned_table_lengths[COPY_COUNT];
static uint32_t placeholder_count;

static void placeholder_record(uint32_t k, unsigned char record[16],
                               size_t *length)
{
    char text[12];
    int used = snprintf(text, sizeof(text), "\001%" PRIu32, k);
    record[0] = (unsigned char) ((unsigned) used << 1);
    memcpy(record + 1, text, (size_t) used);
    *length = (size_t) used + 1;
}

static void free_pinned_tables(void)
{
    atom_list_free(&pinned_atoms);
    free(atom_placeholders);
    atom_placeholders = NULL;
    placeholder_count = 0;
    for (int c = 0; c < COPY_COUNT; c++) {
        free(pinned_tables[c]);
        pinned_tables[c] = NULL;
        pinned_table_lengths[c] = 0;
    }
}

static int build_pinned_tables(void)
{
    AtomList shipping = {0};
    int ok = collect_pinned_atoms(COPY_FULL, &pinned_atoms)
        && collect_pinned_atoms(COPY_SHIPPING, &shipping);
    /* Stripping only removes code, so the shipping copy names no atom the
       full one lacks. */
    for (uint32_t k = 0; ok && k < shipping.count; k++) {
        if (!atom_list_has(&pinned_atoms, shipping.records + shipping.offsets[k],
                           atom_record_length(&shipping, k))) {
            fputs("the shipping bootstrap names an atom the full one does "
                  "not\n", stderr);
            ok = 0;
        }
    }
    if (ok) {
        atom_placeholders = calloc(pinned_atoms.count, 1);
        ok = atom_placeholders != NULL;
    }
    size_t capacities[COPY_COUNT] = {0};
    for (int c = 0; ok && c < COPY_COUNT; c++)
        ok = put_leb128(&pinned_tables[c], &pinned_table_lengths[c],
                        &capacities[c], pinned_atoms.count);
    for (uint32_t k = 0; ok && k < pinned_atoms.count; k++) {
        const unsigned char *record =
            pinned_atoms.records + pinned_atoms.offsets[k];
        size_t length = atom_record_length(&pinned_atoms, k);
        unsigned char placeholder[16];
        size_t placeholder_length = 0;
        if (!atom_list_has(&shipping, record, length)) {
            placeholder_record(k, placeholder, &placeholder_length);
            if (atom_list_has(&pinned_atoms, placeholder,
                              placeholder_length)) {
                fputs("a bootstrap atom collides with a shipping "
                      "placeholder\n", stderr);
                ok = 0;
                break;
            }
            atom_placeholders[k] = 1;
            placeholder_count++;
        }
        for (int c = 0; ok && c < COPY_COUNT; c++) {
            const unsigned char *bytes =
                c == COPY_SHIPPING && atom_placeholders[k] ? placeholder
                                                           : record;
            size_t bytes_length =
                c == COPY_SHIPPING && atom_placeholders[k] ? placeholder_length
                                                           : length;
            if (pinned_table_lengths[c] + bytes_length > capacities[c]) {
                size_t grown = capacities[c] ? capacities[c] : 65536;
                while (grown < pinned_table_lengths[c] + bytes_length)
                    grown *= 2;
                unsigned char *next = realloc(pinned_tables[c], grown);
                if (next == NULL) {
                    ok = 0;
                    break;
                }
                pinned_tables[c] = next;
                capacities[c] = grown;
            }
            memcpy(pinned_tables[c] + pinned_table_lengths[c], bytes,
                   bytes_length);
            pinned_table_lengths[c] += bytes_length;
        }
    }
    atom_list_free(&shipping);
    if (!ok) {
        fputs("could not build the bootstrap atom tables\n", stderr);
        free_pinned_tables();
    }
    return ok;
}

/* Byte arrays twelve to a line, each byte followed by a comma, with
   preprocessor branches between them. A branch's bytes continue the line
   count of the bytes before it, so the bytes both copies share keep their
   places whichever branch precedes them. */
typedef struct {
    FILE *output;
    size_t column;
    int line_open;
} HexWriter;

static void hex_bytes(HexWriter *writer, const unsigned char *bytes,
                      size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (!writer->line_open) {
            fputs("    ", writer->output);
            writer->line_open = 1;
        }
        fprintf(writer->output, "0x%02x,", bytes[i]);
        if (++writer->column == 12) {
            fputc('\n', writer->output);
            writer->column = 0;
            writer->line_open = 0;
        }
    }
}

static void hex_directive(HexWriter *writer, const char *directive)
{
    if (writer->line_open) fputc('\n', writer->output);
    writer->line_open = 0;
    fprintf(writer->output, "%s\n", directive);
}

/* `full` for host and validation builds, `shipping` for the shipping PSP
   build. */
static void hex_variants(HexWriter *writer, const unsigned char *full,
                         size_t full_length, const unsigned char *shipping,
                         size_t shipping_length)
{
    if (full_length == shipping_length
        && memcmp(full, shipping, full_length) == 0) {
        hex_bytes(writer, full, full_length);
        return;
    }
    size_t column = writer->column;
    hex_directive(writer, "#ifdef TILEFINCH_BOOTSTRAP_TEST_PROBES");
    hex_bytes(writer, full, full_length);
    size_t full_column = writer->column;
    hex_directive(writer, "#else");
    writer->column = column;
    hex_bytes(writer, shipping, shipping_length);
    hex_directive(writer, "#endif");
    writer->column = full_column;
}

static void hex_finish(HexWriter *writer)
{
    if (writer->line_open) fputc('\n', writer->output);
    writer->line_open = 0;
    writer->column = 0;
}

static void emit_atom_table(FILE *output)
{
    HexWriter writer = {output, 0, 0};
    fprintf(output,
            "/* The atoms the modules below name by index (JS_PinAtomTable):"
            " %" PRIu32 " atoms. The shipping build's table holds %" PRIu32
            " placeholders where only test probes named an atom. */\n"
            "const unsigned char "
            "TILEFINCH_BOOTSTRAP_SYMBOL(browser_bootstrap_atom_table)[] = {\n",
            pinned_atoms.count, placeholder_count);
    /* The count, then each atom: the two tables differ only in the
       placeholders, which keep every other atom's index. */
    size_t count_length = pinned_table_lengths[COPY_FULL]
        - pinned_atoms.length;
    hex_bytes(&writer, pinned_tables[COPY_FULL], count_length);
    for (uint32_t k = 0; k < pinned_atoms.count; k++) {
        const unsigned char *record =
            pinned_atoms.records + pinned_atoms.offsets[k];
        size_t length = atom_record_length(&pinned_atoms, k);
        if (!atom_placeholders[k]) {
            hex_bytes(&writer, record, length);
            continue;
        }
        unsigned char placeholder[16];
        size_t placeholder_length = 0;
        placeholder_record(k, placeholder, &placeholder_length);
        hex_variants(&writer, record, length, placeholder,
                     placeholder_length);
    }
    hex_finish(&writer);
    fprintf(output,
            "};\nconst size_t "
            "TILEFINCH_BOOTSTRAP_SYMBOL(browser_bootstrap_atom_table_length) =\n"
            "    sizeof(TILEFINCH_BOOTSTRAP_SYMBOL(browser_bootstrap_atom_table));\n"
            "const uint32_t "
            "TILEFINCH_BOOTSTRAP_SYMBOL(browser_bootstrap_atom_count) = %" PRIu32
            ";\n\n",
            pinned_atoms.count);
}

/* The bytes ahead of a serialization's atoms: the version byte and, for
   pinned output, the table's atom count and hash. */
static size_t bytecode_header_length(const uint8_t *bytecode, size_t length)
{
    if (length == 0) return 0;
    if (!(bytecode[0] & 0x80)) return 1;
    const uint8_t *at = bytecode + 1, *end = bytecode + length;
    uint32_t count = 0;
    if (!read_leb128(&at, end, &count) || end - at < 4) return 0;
    return (size_t) (at - bytecode) + 4;
}

static void emit_bytecode_record(FILE *output, const BootstrapInput *input,
                                 BootstrapCopy copy, size_t bytecode_length)
{
    size_t length = 0;
    const char *source = copy_source(input, copy, &length);
    fprintf(output,
            "const BrowserBootstrapBytecode TILEFINCH_BOOTSTRAP_SYMBOL(%s) = {\n"
            "    %s_data, sizeof(%s_data), %zu, %zu, "
            "UINT64_C(0x%016" PRIx64 ")\n};\n",
            input->bytecode_symbol, input->bytecode_symbol,
            input->bytecode_symbol, bytecode_length, length,
            source_hash(source, length));
}

static int compress_lazy_bytecode(const uint8_t *input, size_t input_length,
                                  uint8_t **output, size_t *output_length)
{
    *output = NULL;
    *output_length = 0;
    size_t capacity = BrotliEncoderMaxCompressedSize(input_length);
    if (capacity == 0) capacity = input_length + 64;
    uint8_t *buffer = malloc(capacity);
    if (buffer == NULL) return 0;
    size_t encoded_size = capacity;
    if (!BrotliEncoderCompress(
            9, BROTLI_DEFAULT_WINDOW, BROTLI_MODE_GENERIC,
            input_length, input, &encoded_size, buffer)
        || encoded_size >= input_length) {
        free(buffer);
        return 0;
    }
    *output = buffer;
    *output_length = encoded_size;
    return 1;
}

/* `shared` counts the modules both copies share but for the header. */
static int emit_bytecode(FILE *output, JSContext *const contexts[COPY_COUNT],
                         const BootstrapInput *input, size_t *shared)
{
    /* A function whose locals nothing captures keeps no variable table:
       with the names stripped and no direct eval, nothing reads it, and
       each realm would otherwise copy 12 bytes per argument and local out
       of ROM (JS_WRITE_OBJ_STRIP_UNUSED_LOCALS). Only this generator asks
       for it; page scripts are compiled and cached as before. */
    const int flags = JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_PINNED_ATOMS
        | JS_WRITE_OBJ_STRIP_UNUSED_LOCALS;
    const int pinned = pinned_source(input);
    uint8_t *bytecode[COPY_COUNT] = {NULL, NULL};
    uint8_t *compressed[COPY_COUNT] = {NULL, NULL};
    size_t lengths[COPY_COUNT] = {0, 0}, headers[COPY_COUNT] = {0, 0};
    size_t compressed_lengths[COPY_COUNT] = {0, 0};
    int ok = 1;
    for (int c = 0; ok && c < COPY_COUNT; c++) {
        bytecode[c] = compile_bytecode(contexts[c], input, (BootstrapCopy) c,
                                       flags, &lengths[c]);
        headers[c] = bytecode[c] == NULL
            ? 0 : bytecode_header_length(bytecode[c], lengths[c]);
        ok = headers[c] != 0;
        /* Non-pinned lazy modules already relocate atoms and copy function
           code out of ROM on restore; Brotli-compressing them reclaims
           ~400 KiB of permanent .rodata RAM without affecting eager startup
           or pinned ROM zero-copy execution. */
        if (ok && !pinned) {
            (void) compress_lazy_bytecode(
                bytecode[c], lengths[c], &compressed[c],
                &compressed_lengths[c]);
        }
    }
    int same_raw = ok && input->shipping_source == NULL
        && lengths[COPY_FULL] - headers[COPY_FULL]
               == lengths[COPY_SHIPPING] - headers[COPY_SHIPPING]
        && memcmp(bytecode[COPY_FULL] + headers[COPY_FULL],
                  bytecode[COPY_SHIPPING] + headers[COPY_SHIPPING],
                  lengths[COPY_FULL] - headers[COPY_FULL]) == 0;
    if (ok && same_raw && compressed[COPY_FULL] == NULL
        && compressed[COPY_SHIPPING] == NULL) {
        HexWriter writer = {output, 0, 0};
        fprintf(output, "static const unsigned char %s_data[] = {\n",
                input->bytecode_symbol);
        hex_variants(&writer, bytecode[COPY_FULL], headers[COPY_FULL],
                     bytecode[COPY_SHIPPING], headers[COPY_SHIPPING]);
        hex_bytes(&writer, bytecode[COPY_FULL] + headers[COPY_FULL],
                  lengths[COPY_FULL] - headers[COPY_FULL]);
        hex_finish(&writer);
        fputs("};\n", output);
        emit_bytecode_record(output, input, COPY_FULL, lengths[COPY_FULL]);
        (*shared)++;
    } else if (ok) {
        if (same_raw) (*shared)++;
        for (int c = 0; c < COPY_COUNT; c++) {
            const uint8_t *stored = compressed[c] != NULL
                ? compressed[c] : bytecode[c];
            size_t stored_length = compressed[c] != NULL
                ? compressed_lengths[c] : lengths[c];
            HexWriter writer = {output, 0, 0};
            fputs(c == COPY_FULL ? "#ifdef TILEFINCH_BOOTSTRAP_TEST_PROBES\n"
                                 : "#else\n", output);
            fprintf(output, "static const unsigned char %s_data[] = {\n",
                    input->bytecode_symbol);
            hex_bytes(&writer, stored, stored_length);
            hex_finish(&writer);
            fputs("};\n", output);
            emit_bytecode_record(output, input, (BootstrapCopy) c, lengths[c]);
        }
        fputs("#endif\n", output);
    }
    fputc('\n', output);
    for (int c = 0; c < COPY_COUNT; c++) {
        free(compressed[c]);
        if (bytecode[c] != NULL) js_free(contexts[c], bytecode[c]);
    }
    return ok && !ferror(output);
}

static int emit_bytecode_file(FILE *output)
{
    JSRuntime *runtimes[COPY_COUNT] = {NULL, NULL};
    JSContext *contexts[COPY_COUNT] = {NULL, NULL};
    int ok = build_pinned_tables();
    for (int c = 0; ok && c < COPY_COUNT; c++) {
        runtimes[c] = JS_NewRuntime();
        ok = runtimes[c] != NULL;
        if (ok) set_strip_info(runtimes[c]);
        if (ok && JS_PinAtomTable(runtimes[c], pinned_tables[c],
                                  pinned_table_lengths[c]) != 0) {
            fputs("could not pin the bootstrap atom table\n", stderr);
            ok = 0;
        }
        if (ok) {
            contexts[c] = JS_NewContext(runtimes[c]);
            ok = contexts[c] != NULL;
            if (!ok)
                fputs("could not create QuickJS generator context\n", stderr);
        }
    }
    size_t modules = 0, shared = 0;
    if (ok) {
        fputs("/* Generated from src/bootstrap/sources.def. Do not edit. */\n"
              "#include \"js_runtime_internal.h\"\n\n", output);
        emit_atom_table(output);
    }
    for (size_t i = 0; ok && i < input_count; i++) {
        if (inputs[i].bytecode_symbol == NULL) continue;
        modules++;
        int guarded = begin_optional_module(output, &inputs[i]);
        ok = emit_bytecode(output, contexts, &inputs[i], &shared);
        if (guarded) fputs("#endif\n", output);
    }
    if (ok)
        printf("bootstrap: %zu of %zu modules differ in the shipping copy; "
               "%" PRIu32 " pinned atoms replaced by placeholders\n",
               modules - shared, modules, placeholder_count);
    for (int c = 0; c < COPY_COUNT; c++) {
        if (contexts[c] != NULL) JS_FreeContext(contexts[c]);
        if (runtimes[c] != NULL) JS_FreeRuntime(runtimes[c]);
    }
    free_pinned_tables();
    return ok && !ferror(output);
}

static int generate_file(const char *path, int (*emit)(FILE *))
{
    char temporary_path[PATH_MAX];
    if (!make_suffix_path(temporary_path, sizeof(temporary_path), path,
                          ".tmp")) {
        fprintf(stderr, "generated output path is too long: %s\n", path);
        return 0;
    }
    FILE *output = fopen(temporary_path, "wb");
    int ok = output != NULL && emit(output);
    if (output != NULL && fclose(output) != 0) ok = 0;
    if (ok && rename(temporary_path, path) != 0) ok = 0;
    if (!ok) {
        fprintf(stderr, "could not generate %s\n", path);
        remove(temporary_path);
    }
    return ok;
}

static int generate(const char *source_directory, const char *source_output,
                    const char *bytecode_output)
{
    int ok = load_sources(source_directory)
        && generate_file(source_output, emit_source_file)
        && generate_file(bytecode_output, emit_bytecode_file);
    free_sources();
    return ok;
}

static int files_equal(const char *left_path, const char *right_path)
{
    FILE *left = fopen(left_path, "rb");
    FILE *right = fopen(right_path, "rb");
    if (left == NULL || right == NULL) {
        if (left != NULL) fclose(left);
        if (right != NULL) fclose(right);
        return 0;
    }
    int equal = 1;
    for (;;) {
        unsigned char left_buffer[8192];
        unsigned char right_buffer[8192];
        size_t left_length = fread(left_buffer, 1, sizeof(left_buffer), left);
        size_t right_length =
            fread(right_buffer, 1, sizeof(right_buffer), right);
        if (left_length != right_length
            || memcmp(left_buffer, right_buffer, left_length) != 0) {
            equal = 0;
            break;
        }
        if (left_length < sizeof(left_buffer)) {
            if (ferror(left) || ferror(right)) equal = 0;
            break;
        }
    }
    if (fclose(left) != 0 || fclose(right) != 0) equal = 0;
    return equal;
}

static int check_generated(const char *source_directory,
                           const char *source_output,
                           const char *bytecode_output,
                           const char *scratch_directory)
{
    char source_check[PATH_MAX];
    char bytecode_check[PATH_MAX];
    long process_id = (long) tilefinch_process_id();
    int source_length = snprintf(
        source_check, sizeof(source_check),
        "%s/tilefinch-bootstrap-source-%ld.check", scratch_directory,
        process_id);
    int bytecode_length = snprintf(
        bytecode_check, sizeof(bytecode_check),
        "%s/tilefinch-bootstrap-bytecode-%ld.check", scratch_directory,
        process_id);
    if (source_length <= 0 || (size_t) source_length >= sizeof(source_check)
        || bytecode_length <= 0
        || (size_t) bytecode_length >= sizeof(bytecode_check)) {
        fputs("generated check path is too long\n", stderr);
        return 0;
    }
    int generated =
        generate(source_directory, source_check, bytecode_check);
    int source_equal = generated && files_equal(source_output, source_check);
    int bytecode_equal =
        generated && files_equal(bytecode_output, bytecode_check);
    remove(source_check);
    remove(bytecode_check);
    if (!source_equal || !bytecode_equal) {
        fputs("bootstrap generated files are stale; build target "
              "regenerate_tilefinch_bootstrap\n", stderr);
        return 0;
    }
    return 1;
}

static void usage(const char *program)
{
    fprintf(stderr,
            "usage: %s SOURCE_DIR OUTPUT_SOURCE_C OUTPUT_BYTECODE_C\n"
            "       %s --check SOURCE_DIR SOURCE_C BYTECODE_C SCRATCH_DIR\n",
            program, program);
}

int main(int argc, char **argv)
{
    if (argc == 6 && strcmp(argv[1], "--check") == 0) {
        return check_generated(argv[2], argv[3], argv[4], argv[5]) ? 0 : 1;
    }
    if (argc == 4) {
        return generate(argv[1], argv[2], argv[3]) ? 0 : 1;
    }
    usage(argv[0]);
    return 2;
}
