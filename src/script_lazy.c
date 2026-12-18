#include "tilefinch/script_lazy.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define SCRIPT_LAZY_FACTORY_LIMIT 4096u
#define SCRIPT_LAZY_SCAN_BYTE_LIMIT (8u * 1024u * 1024u)
#define SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT 2048u
#define SCRIPT_LAZY_TEMPLATE_DEPTH_LIMIT 64u

#define js_malloc(b, s) \
    budget_malloc_category((b), BUDGET_CATEGORY_JAVASCRIPT, (s))
#define js_realloc(b, p, s) \
    budget_realloc_category((b), BUDGET_CATEGORY_JAVASCRIPT, (p), (s))

typedef enum {
    JS_TOKEN_EOF = 0,
    JS_TOKEN_IDENTIFIER,
    JS_TOKEN_NUMBER,
    JS_TOKEN_STRING,
    JS_TOKEN_TEMPLATE,
    JS_TOKEN_REGEX,
    JS_TOKEN_PUNCTUATOR,
    JS_TOKEN_INVALID
} JsTokenKind;

typedef struct {
    JsTokenKind kind;
    size_t begin;
    size_t end;
} JsToken;

typedef struct {
    const char *source;
    size_t length;
    size_t offset;
    size_t *work_remaining;
    unsigned template_depth;
    bool expression_expected;
    bool failed;
} JsLexer;

static bool lexer_next(JsLexer *lexer, JsToken *token);

/* Most external scripts are not Webpack chunk registrations.  Reject them
   without tokenizing the whole body: every accepted envelope necessarily
   contains one of these roots before its first factory table.  A banner
   larger than the bounded prefix merely opts that script into the ordinary
   eager path; it never changes author-visible behavior. */
static bool has_bounded_webpack_signature(const char *source, size_t length,
                                          bool module)
{
    static const char *const common_signatures[] = {
        "self.webpack",
        "window.webpack",
        "globalThis.webpack",
        "self.rspack",
        "window.rspack",
        "globalThis.rspack",
        ".__LOADABLE_LOADED_CHUNKS__",
        "self.TURBOPACK",
        "window.TURBOPACK",
        "globalThis.TURBOPACK",
        "self[\"TURBOPACK",
        "window[\"TURBOPACK",
        "globalThis[\"TURBOPACK",
        "self['TURBOPACK",
        "window['TURBOPACK",
        "globalThis['TURBOPACK"
    };
    static const char *const classic_signatures[] = {
        "this.webpack",
        "this.rspack",
        "this.TURBOPACK",
        "this[\"TURBOPACK",
        "this['TURBOPACK",
        "||[]).push([[",
        "typeof exports",
        "__esModule"
    };
    static const char *const module_signatures[] = {
        "__webpack_modules__"
    };
    size_t limit = length < SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT
        ? length : SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT;
    const char *const *lists[2] = {
        common_signatures,
        module ? module_signatures : classic_signatures
    };
    size_t counts[2] = {
        sizeof(common_signatures) / sizeof(common_signatures[0]),
        module ? sizeof(module_signatures) / sizeof(module_signatures[0])
               : sizeof(classic_signatures) / sizeof(classic_signatures[0])
    };
    for (size_t l = 0; l < 2; l++) {
        for (size_t i = 0; i < counts[l]; i++) {
            size_t signature_length = strlen(lists[l][i]);
            if (signature_length > limit) continue;
            for (size_t at = 0; at <= limit - signature_length; at++) {
                if (source[at] == lists[l][i][0]
                    && memcmp(source + at, lists[l][i],
                              signature_length) == 0) return true;
            }
        }
    }
    return false;
}

/* A UTF-8 byte order mark is not part of the script (the HTML decoder
   drops it); m.vk.com serves its Webpack chunks with one. */
static size_t utf8_bom_length(const char *source, size_t length)
{
    return length >= 3u && (unsigned char) source[0] == 0xefu
            && (unsigned char) source[1] == 0xbbu
            && (unsigned char) source[2] == 0xbfu
        ? 3u : 0u;
}

/* Byte classes of the "C" locale's <ctype.h> predicates the lexer used to
   call per byte (the program never changes locale), plus the lexer's own
   identifier rule: one table load instead of a library call. */
enum {
    LEX_SPACE = 1u,      /* isspace: \t \n \v \f \r and space */
    LEX_ID_START = 2u,   /* isalpha, '_', '$', or any byte >= 0x80 */
    LEX_DIGIT = 4u,      /* isdigit */
    LEX_ALNUM = 8u       /* isalnum */
};

#define LEX_ROW16(value) value, value, value, value, value, value, value, \
    value, value, value, value, value, value, value, value, value

static const uint8_t lex_class[256] = {
    /* 0x00 */ 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* \t \n \v \f \r */ LEX_SPACE, LEX_SPACE, LEX_SPACE, LEX_SPACE,
    LEX_SPACE, 0, 0,
    /* 0x10 */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* ' ' */ LEX_SPACE, 0, 0, 0,
    /* '$' */ LEX_ID_START, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* '0'-'9' */ LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM,
    LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM,
    LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM,
    LEX_DIGIT | LEX_ALNUM, LEX_DIGIT | LEX_ALNUM,
    0, 0, 0, 0, 0, 0,
    /* '@' */ 0,
    /* 'A'-'Z' */
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    /* [ \ ] ^ */ 0, 0, 0, 0,
    /* '_' */ LEX_ID_START,
    /* '`' */ 0,
    /* 'a'-'z' */
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    LEX_ID_START | LEX_ALNUM, LEX_ID_START | LEX_ALNUM,
    /* { | } ~ DEL */ 0, 0, 0, 0, 0,
    /* 0x80-0xff */
    LEX_ROW16(LEX_ID_START), LEX_ROW16(LEX_ID_START),
    LEX_ROW16(LEX_ID_START), LEX_ROW16(LEX_ID_START),
    LEX_ROW16(LEX_ID_START), LEX_ROW16(LEX_ID_START),
    LEX_ROW16(LEX_ID_START), LEX_ROW16(LEX_ID_START)
};

#undef LEX_ROW16

static inline bool lex_is(unsigned char byte, unsigned mask)
{
    return (lex_class[byte] & mask) != 0;
}

static inline bool identifier_start(unsigned char byte)
{
    return lex_is(byte, LEX_ID_START);
}

static inline bool identifier_continue(unsigned char byte)
{
    return lex_is(byte, LEX_ID_START | LEX_DIGIT);
}

static inline bool bytes_equal(const char *source, const JsToken *token,
                               const char *expected)
{
    size_t length = strlen(expected);
    return token->end - token->begin == length
        && memcmp(source + token->begin, expected, length) == 0;
}

/* bytes_equal for a one-byte expected text: the planner's delimiter
   checks, which run for every punctuator. */
static inline bool token_is(const char *source, const JsToken *token,
                            char expected)
{
    return token->end - token->begin == 1u
        && source[token->begin] == expected;
}

static bool keyword_expects_expression(const char *source,
                                       const JsToken *token)
{
    /* await case delete do else in instanceof new of return throw typeof
       void yield, by length. */
    const char *text = source + token->begin;
    switch (token->end - token->begin) {
    case 2:
        return memcmp(text, "do", 2) == 0 || memcmp(text, "in", 2) == 0
            || memcmp(text, "of", 2) == 0;
    case 3:
        return memcmp(text, "new", 3) == 0;
    case 4:
        return memcmp(text, "case", 4) == 0 || memcmp(text, "else", 4) == 0
            || memcmp(text, "void", 4) == 0;
    case 5:
        return memcmp(text, "await", 5) == 0
            || memcmp(text, "throw", 5) == 0
            || memcmp(text, "yield", 5) == 0;
    case 6:
        return memcmp(text, "delete", 6) == 0
            || memcmp(text, "return", 6) == 0
            || memcmp(text, "typeof", 6) == 0;
    case 10:
        return memcmp(text, "instanceof", 10) == 0;
    default:
        return false;
    }
}

/* Length of the longest punctuator starting at `at`, or 1: the operators
   >>>=; **= &&= ||= (two question marks)= === !== >>> <<= >>= ...;
   => == != <= >= ++ -- && || (two question marks) ** << >> += -= *= /= %=
   &= |= ^= ?. -- the list the lexer used to scan with strlen and memcmp per
   operator per token. An operator matches only when all of its bytes are
   present. (The question-mark pairs are spelled out: two of them start a C
   trigraph.) */
static size_t punctuator_length(const char *source, size_t length,
                                size_t at)
{
    size_t left = length - at;
    char c1 = left > 1 ? source[at + 1] : '\0';
    char c2 = left > 2 ? source[at + 2] : '\0';
    char c3 = left > 3 ? source[at + 3] : '\0';
    switch (source[at]) {
    case '>':
        if (c1 == '>') {
            if (c2 == '>') return c3 == '=' ? 4u : 3u;
            return c2 == '=' ? 3u : 2u;
        }
        return c1 == '=' ? 2u : 1u;
    case '<':
        if (c1 == '<') return c2 == '=' ? 3u : 2u;
        return c1 == '=' ? 2u : 1u;
    case '=':
        if (c1 == '=') return c2 == '=' ? 3u : 2u;
        return c1 == '>' ? 2u : 1u;
    case '!':
        if (c1 == '=') return c2 == '=' ? 3u : 2u;
        return 1u;
    case '*':
        if (c1 == '*') return c2 == '=' ? 3u : 2u;
        return c1 == '=' ? 2u : 1u;
    case '&':
        if (c1 == '&') return c2 == '=' ? 3u : 2u;
        return c1 == '=' ? 2u : 1u;
    case '|':
        if (c1 == '|') return c2 == '=' ? 3u : 2u;
        return c1 == '=' ? 2u : 1u;
    case '?':
        if (c1 == '?') return c2 == '=' ? 3u : 2u;
        return c1 == '.' ? 2u : 1u;
    case '+':
        return c1 == '+' || c1 == '=' ? 2u : 1u;
    case '-':
        return c1 == '-' || c1 == '=' ? 2u : 1u;
    case '/':
    case '%':
    case '^':
        return c1 == '=' ? 2u : 1u;
    case '.':
        return c1 == '.' && c2 == '.' ? 3u : 1u;
    default:
        return 1u;
    }
}

static bool skip_quoted(JsLexer *lexer, unsigned char quote, size_t *end)
{
    size_t at = lexer->offset + 1;
    while (at < lexer->length) {
        unsigned char byte = (unsigned char) lexer->source[at++];
        if (byte == quote) {
            *end = at;
            return true;
        }
        if (byte == '\\') {
            if (at >= lexer->length) return false;
            unsigned char escaped = (unsigned char) lexer->source[at++];
            if (escaped == '\r' && at < lexer->length
                && lexer->source[at] == '\n') at++;
            continue;
        }
        if (byte == '\r' || byte == '\n') return false;
    }
    return false;
}

static bool skip_regular_expression(JsLexer *lexer, size_t *end)
{
    size_t at = lexer->offset + 1;
    bool character_class = false;
    while (at < lexer->length) {
        unsigned char byte = (unsigned char) lexer->source[at++];
        if (byte == '\r' || byte == '\n') return false;
        if (byte == '\\') {
            if (at >= lexer->length) return false;
            at++;
            continue;
        }
        if (byte == '[') character_class = true;
        else if (byte == ']') character_class = false;
        else if (byte == '/' && !character_class) {
            while (at < lexer->length
                   && identifier_continue(
                       (unsigned char) lexer->source[at])) at++;
            *end = at;
            return true;
        }
    }
    return false;
}

/* Template raw text is not JavaScript token text.  Its ${...} substitutions
   are, so scan each substitution with the same lexer and delimiter rules;
   this handles nested strings, regular expressions, and templates without
   treating their braces as factory-body braces. */
static bool skip_template(JsLexer *lexer, size_t *end)
{
    if (lexer->template_depth >= SCRIPT_LAZY_TEMPLATE_DEPTH_LIMIT) {
        lexer->failed = true;
        return false;
    }
    size_t at = lexer->offset + 1;
    while (at < lexer->length) {
        unsigned char byte = (unsigned char) lexer->source[at++];
        if (byte == '\\') {
            if (at >= lexer->length) return false;
            at++;
            continue;
        }
        if (byte == '`') {
            *end = at;
            return true;
        }
        if (byte != '$' || at >= lexer->length
            || lexer->source[at] != '{') continue;
        at++;
        JsLexer expression = {
            .source = lexer->source,
            .length = lexer->length,
            .offset = at,
            .work_remaining = lexer->work_remaining,
            .template_depth = lexer->template_depth + 1u,
            .expression_expected = true
        };
        size_t depth = 1;
        while (depth != 0) {
            JsToken token;
            if (!lexer_next(&expression, &token)
                || token.kind == JS_TOKEN_EOF) return false;
            if (token.kind != JS_TOKEN_PUNCTUATOR) continue;
            if (token_is(expression.source, &token, '{')) depth++;
            else if (token_is(expression.source, &token, '}')) depth--;
        }
        at = expression.offset;
    }
    return false;
}

static void lexer_update_expression_state(JsLexer *lexer,
                                          const JsToken *token)
{
    if (token->kind == JS_TOKEN_IDENTIFIER) {
        lexer->expression_expected = keyword_expects_expression(
            lexer->source, token);
        return;
    }
    if (token->kind == JS_TOKEN_NUMBER || token->kind == JS_TOKEN_STRING
        || token->kind == JS_TOKEN_TEMPLATE || token->kind == JS_TOKEN_REGEX) {
        lexer->expression_expected = false;
        return;
    }
    if (token->kind != JS_TOKEN_PUNCTUATOR) return;
    const char *text = lexer->source + token->begin;
    size_t length = token->end - token->begin;
    if ((length == 1u
         && (text[0] == ')' || text[0] == ']' || text[0] == '}'))
        || (length == 2u && text[0] == text[1]
            && (text[0] == '+' || text[0] == '-'))) {
        lexer->expression_expected = false;
    } else {
        lexer->expression_expected = true;
    }
}

static bool lexer_skip_space_and_comments(JsLexer *lexer)
{
    while (lexer->offset < lexer->length) {
        unsigned char byte = (unsigned char) lexer->source[lexer->offset];
        if (lex_is(byte, LEX_SPACE)) {
            lexer->offset++;
            continue;
        }
        if (byte != '/' || lexer->offset + 1 >= lexer->length) return true;
        unsigned char next = (unsigned char) lexer->source[lexer->offset + 1];
        if (next == '/') {
            lexer->offset += 2;
            while (lexer->offset < lexer->length
                   && lexer->source[lexer->offset] != '\r'
                   && lexer->source[lexer->offset] != '\n') lexer->offset++;
            continue;
        }
        if (next != '*') return true;
        lexer->offset += 2;
        bool closed = false;
        while (lexer->offset + 1 < lexer->length) {
            if (lexer->source[lexer->offset] == '*'
                && lexer->source[lexer->offset + 1] == '/') {
                lexer->offset += 2;
                closed = true;
                break;
            }
            lexer->offset++;
        }
        if (!closed) {
            lexer->failed = true;
            return false;
        }
    }
    return true;
}

static bool lexer_next(JsLexer *lexer, JsToken *token)
{
    memset(token, 0, sizeof(*token));
    if (lexer == NULL || lexer->failed || lexer->work_remaining == NULL
        || *lexer->work_remaining == 0
        || !lexer_skip_space_and_comments(lexer)) return false;
    (*lexer->work_remaining)--;
    token->begin = lexer->offset;
    if (lexer->offset == lexer->length) {
        token->kind = JS_TOKEN_EOF;
        token->end = lexer->offset;
        return true;
    }
    unsigned char byte = (unsigned char) lexer->source[lexer->offset];
    size_t end = lexer->offset + 1;
    if (identifier_start(byte)) {
        while (end < lexer->length
               && identifier_continue(
                   (unsigned char) lexer->source[end])) end++;
        token->kind = JS_TOKEN_IDENTIFIER;
    } else if (lex_is(byte, LEX_DIGIT)
               || (byte == '.' && end < lexer->length
                   && lex_is((unsigned char) lexer->source[end],
                             LEX_DIGIT))) {
        while (end < lexer->length) {
            unsigned char part = (unsigned char) lexer->source[end];
            if (!lex_is(part, LEX_ALNUM) && part != '.' && part != '_')
                break;
            end++;
        }
        token->kind = JS_TOKEN_NUMBER;
    } else if (byte == '\'' || byte == '"') {
        if (!skip_quoted(lexer, byte, &end)) {
            lexer->failed = true;
            token->kind = JS_TOKEN_INVALID;
            return false;
        }
        token->kind = JS_TOKEN_STRING;
    } else if (byte == '`') {
        if (!skip_template(lexer, &end)) {
            lexer->failed = true;
            token->kind = JS_TOKEN_INVALID;
            return false;
        }
        token->kind = JS_TOKEN_TEMPLATE;
    } else if (byte == '/' && lexer->expression_expected
               && (end >= lexer->length
                   || (lexer->source[end] != '/'
                       && lexer->source[end] != '*'))) {
        if (!skip_regular_expression(lexer, &end)) {
            lexer->failed = true;
            token->kind = JS_TOKEN_INVALID;
            return false;
        }
        token->kind = JS_TOKEN_REGEX;
    } else {
        end = lexer->offset + punctuator_length(
            lexer->source, lexer->length, lexer->offset);
        token->kind = JS_TOKEN_PUNCTUATOR;
    }
    token->end = end;
    lexer->offset = end;
    lexer_update_expression_state(lexer, token);
    return true;
}

static bool expect_token(JsLexer *lexer, const char *text, JsToken *result)
{
    JsToken token;
    if (!lexer_next(lexer, &token) || !bytes_equal(lexer->source, &token, text)) {
        return false;
    }
    if (result != NULL) *result = token;
    return true;
}

static bool append_resource_loader_statement(
    ScriptResourceLoaderPlan *plan, size_t offset, size_t length)
{
    if (plan == NULL || length == 0
        || plan->statement_count >= SCRIPT_LAZY_FACTORY_LIMIT
        || length > SIZE_MAX - plan->statement_source_bytes) return false;
    if (plan->statement_count == plan->statement_capacity) {
        size_t capacity = plan->statement_capacity == 0
            ? 32 : plan->statement_capacity * 2;
        if (capacity > SCRIPT_LAZY_FACTORY_LIMIT) {
            capacity = SCRIPT_LAZY_FACTORY_LIMIT;
        }
        if (capacity > SIZE_MAX / sizeof(*plan->statements)) return false;
        ScriptResourceLoaderStatement *grown = js_realloc(
            plan->budget, plan->statements,
            capacity * sizeof(*plan->statements));
        if (grown == NULL) return false;
        plan->statements = grown;
        plan->statement_capacity = capacity;
    }
    plan->statements[plan->statement_count++] =
        (ScriptResourceLoaderStatement) {
            .source_offset = offset,
            .source_length = length
        };
    plan->statement_source_bytes += length;
    if (length > plan->largest_statement_bytes) {
        plan->largest_statement_bytes = length;
    }
    return true;
}

bool script_resource_loader_plan_create(
    Budget *budget, const char *source, size_t source_length,
    ScriptResourceLoaderPlan *plan)
{
    if (plan != NULL) memset(plan, 0, sizeof(*plan));
    static const char signature[] = "mw.loader.impl";
    if (budget == NULL || source == NULL || source_length == 0
        || source_length > SCRIPT_LAZY_SCAN_BYTE_LIMIT || plan == NULL
        || memchr(source, '\0', source_length) != NULL) return false;
    size_t prefix = source_length < SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT
        ? source_length : SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT;
    bool has_signature = false;
    for (size_t at = 0; at + sizeof(signature) - 1 <= prefix; at++) {
        if (source[at] == signature[0]
            && memcmp(source + at, signature, sizeof(signature) - 1) == 0) {
            has_signature = true;
            break;
        }
    }
    if (!has_signature) return false;

    plan->budget = budget;
    size_t work_remaining = source_length + 64u;
    JsLexer lexer = {
        .source = source,
        .length = source_length,
        .offset = utf8_bom_length(source, source_length),
        .work_remaining = &work_remaining,
        .expression_expected = true
    };
    for (;;) {
        JsToken token;
        if (!lexer_next(&lexer, &token)) goto reject;
        if (token.kind == JS_TOKEN_EOF) break;
        size_t statement_begin = token.begin;
        if (!bytes_equal(source, &token, "mw")
            || !expect_token(&lexer, ".", NULL)
            || !expect_token(&lexer, "loader", NULL)
            || !expect_token(&lexer, ".", NULL)
            || !expect_token(&lexer, "impl", NULL)
            || !expect_token(&lexer, "(", NULL)) goto reject;
        size_t round = 1, square = 0, curly = 0;
        JsToken end = {0};
        while (round != 0) {
            if (!lexer_next(&lexer, &end)
                || end.kind == JS_TOKEN_EOF
                || end.kind == JS_TOKEN_INVALID) goto reject;
            if (end.kind != JS_TOKEN_PUNCTUATOR) continue;
            if (token_is(source, &end, '(')) round++;
            else if (token_is(source, &end, ')')) {
                if (round == 0) goto reject;
                round--;
            } else if (token_is(source, &end, '[')) square++;
            else if (token_is(source, &end, ']')) {
                if (square == 0) goto reject;
                square--;
            } else if (token_is(source, &end, '{')) curly++;
            else if (token_is(source, &end, '}')) {
                if (curly == 0) goto reject;
                curly--;
            }
        }
        if (square != 0 || curly != 0) goto reject;
        size_t statement_end = end.end;
        size_t saved_offset = lexer.offset;
        JsToken separator;
        if (!lexer_next(&lexer, &separator)) goto reject;
        if (token_is(source, &separator, ';')) {
            statement_end = separator.end;
        } else {
            lexer.offset = saved_offset;
        }
        if (!append_resource_loader_statement(
                plan, statement_begin, statement_end - statement_begin)) {
            goto reject;
        }
    }
    if (plan->statement_count == 0) goto reject;
    return true;

reject:
    script_resource_loader_plan_destroy(plan);
    return false;
}

void script_resource_loader_plan_destroy(ScriptResourceLoaderPlan *plan)
{
    if (plan == NULL) return;
    budget_free(plan->budget, plan->statements);
    memset(plan, 0, sizeof(*plan));
}

static bool recognized_root(const char *source, const JsToken *token,
                            bool module)
{
    return token->kind == JS_TOKEN_IDENTIFIER
        && (bytes_equal(source, token, "self")
            || bytes_equal(source, token, "window")
            || bytes_equal(source, token, "globalThis")
            || (!module && bytes_equal(source, token, "this")));
}

static bool recognized_turbopack_prop(const char *source, const JsToken *token,
                                      bool bracketed)
{
    static const char prefix[] = "TURBOPACK";
    size_t plen = sizeof(prefix) - 1u;
    size_t length = token->end - token->begin;
    if (!bracketed) {
        return token->kind == JS_TOKEN_IDENTIFIER
            && length >= plen
            && memcmp(source + token->begin, prefix, plen) == 0;
    }
    if (token->kind != JS_TOKEN_STRING || length < plen + 2u) return false;
    if (memchr(source + token->begin + 1u, '\\', length - 2u) != NULL)
        return false;
    return memcmp(source + token->begin + 1u, prefix, plen) == 0;
}

static bool tokens_equal(const char *source, const JsToken *a,
                         const JsToken *b)
{
    size_t alen = a->end - a->begin;
    size_t blen = b->end - b->begin;
    return alen == blen
        && memcmp(source + a->begin, source + b->begin, alen) == 0;
}

/* Skip a balanced expression starting with `first` up to (and consuming) a
   top-level `terminator` (',' or `close_char`), returning that delimiter in
   `*out_delim`. */
static bool skip_balanced_item(JsLexer *lexer, const JsToken *first,
                               char close_char, JsToken *out_delim)
{
    size_t round = 0, square = 0, curly = 0;
    JsToken token = *first;
    for (;;) {
        if (token.kind == JS_TOKEN_EOF || token.kind == JS_TOKEN_INVALID)
            return false;
        if (token.kind == JS_TOKEN_PUNCTUATOR) {
            if (round == 0 && square == 0 && curly == 0
                && (token_is(lexer->source, &token, ',')
                    || token_is(lexer->source, &token, close_char))) {
                *out_delim = token;
                return true;
            }
            if (token_is(lexer->source, &token, '(')) round++;
            else if (token_is(lexer->source, &token, '[')) square++;
            else if (token_is(lexer->source, &token, '{')) curly++;
            else if (token_is(lexer->source, &token, ')')) {
                if (round == 0) return false;
                round--;
            } else if (token_is(lexer->source, &token, ']')) {
                if (square == 0) return false;
                square--;
            } else if (token_is(lexer->source, &token, '}')) {
                if (curly == 0) return false;
                curly--;
            }
        }
        if (!lexer_next(lexer, &token)) return false;
    }
}

static bool recognized_chunk_name(const char *source, const JsToken *token)
{
    static const char webpack_prefix[] = "webpack";
    static const char rspack_prefix[] = "rspack";
    static const char loadable_name[] = "__LOADABLE_LOADED_CHUNKS__";
    size_t length = token->end - token->begin;
    if (token->kind != JS_TOKEN_IDENTIFIER) return false;
    if (length >= sizeof(webpack_prefix) - 1
        && memcmp(source + token->begin, webpack_prefix,
                  sizeof(webpack_prefix) - 1) == 0) return true;
    if (length >= sizeof(rspack_prefix) - 1
        && memcmp(source + token->begin, rspack_prefix,
                  sizeof(rspack_prefix) - 1) == 0) return true;
    return length == sizeof(loadable_name) - 1
        && memcmp(source + token->begin, loadable_name,
                  sizeof(loadable_name) - 1) == 0;
}

static bool append_factory(ScriptLazyWebpackPlan *plan,
                           const ScriptLazyFactory *factory)
{
    if (plan->factory_count >= SCRIPT_LAZY_FACTORY_LIMIT) return false;
    if (plan->factory_count == plan->factory_capacity) {
        size_t capacity = plan->factory_capacity == 0
            ? 64 : plan->factory_capacity * 2;
        if (capacity > SCRIPT_LAZY_FACTORY_LIMIT) {
            capacity = SCRIPT_LAZY_FACTORY_LIMIT;
        }
        if (capacity > SIZE_MAX / sizeof(*plan->factories)) return false;
        ScriptLazyFactory *grown = js_realloc(
            plan->budget, plan->factories,
            capacity * sizeof(*plan->factories));
        if (grown == NULL) return false;
        plan->factories = grown;
        plan->factory_capacity = capacity;
    }
    if (factory->source_length > SIZE_MAX - plan->factory_source_bytes) {
        return false;
    }
    plan->factories[plan->factory_count++] = *factory;
    plan->factory_source_bytes += factory->source_length;
    if (factory->source_length > plan->largest_factory_bytes) {
        plan->largest_factory_bytes = factory->source_length;
    }
    return true;
}

static bool parse_parameters(JsLexer *lexer, bool parenthesized,
                             uint8_t *arity)
{
    size_t count = 0;
    if (parenthesized) {
        JsToken token;
        if (!lexer_next(lexer, &token)) return false;
        if (token_is(lexer->source, &token, ')')) {
            *arity = 0;
            return true;
        }
        for (;;) {
            if (token.kind != JS_TOKEN_IDENTIFIER || count >= 3) return false;
            count++;
            if (!lexer_next(lexer, &token)) return false;
            if (token_is(lexer->source, &token, ')')) break;
            if (!token_is(lexer->source, &token, ',')
                || !lexer_next(lexer, &token)) return false;
        }
    } else {
        count = 1;
    }
    *arity = (uint8_t) count;
    return true;
}

static bool parse_factory(JsLexer *lexer, const JsToken *first,
                          ScriptLazyFactory *factory, bool *uses_import_meta)
{
    memset(factory, 0, sizeof(*factory));
    if (uses_import_meta != NULL) *uses_import_meta = false;
    factory->source_offset = first->begin;
    JsToken token;
    if (bytes_equal(lexer->source, first, "function")) {
        factory->kind = SCRIPT_LAZY_FACTORY_FUNCTION;
        if (!expect_token(lexer, "(", NULL)
            || !parse_parameters(lexer, true, &factory->arity)
            || !expect_token(lexer, "{", &token)) return false;
    } else {
        factory->kind = SCRIPT_LAZY_FACTORY_ARROW;
        if (token_is(lexer->source, first, '(')) {
            if (!parse_parameters(lexer, true, &factory->arity)) return false;
        } else if (first->kind == JS_TOKEN_IDENTIFIER) {
            factory->arity = 1;
        } else {
            return false;
        }
        if (!expect_token(lexer, "=>", NULL)
            || !expect_token(lexer, "{", &token)) return false;
    }
    size_t braces = 1;
    uint8_t meta_state = 0; /* 1: saw import, 2: saw import. */
    while (braces != 0) {
        if (!lexer_next(lexer, &token) || token.kind == JS_TOKEN_EOF) {
            return false;
        }
        if (uses_import_meta != NULL && !*uses_import_meta) {
            if (meta_state == 2 && token.kind == JS_TOKEN_IDENTIFIER
                && bytes_equal(lexer->source, &token, "meta")) {
                *uses_import_meta = true;
            } else if (meta_state == 1 && token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(lexer->source, &token, '.')) {
                meta_state = 2;
            } else if (token.kind == JS_TOKEN_IDENTIFIER
                       && bytes_equal(lexer->source, &token, "import")) {
                meta_state = 1;
            } else {
                meta_state = 0;
            }
        }
        if (token.kind != JS_TOKEN_PUNCTUATOR) continue;
        if (token_is(lexer->source, &token, '{')) braces++;
        else if (token_is(lexer->source, &token, '}')) braces--;
    }
    factory->source_length = token.end - factory->source_offset;
    return factory->source_length != 0;
}

static bool parse_method_factory(JsLexer *lexer, const JsToken *open_paren,
                                 ScriptLazyFactory *factory,
                                 bool *uses_import_meta)
{
    memset(factory, 0, sizeof(*factory));
    if (uses_import_meta != NULL) *uses_import_meta = false;
    factory->kind = SCRIPT_LAZY_FACTORY_METHOD;
    factory->source_offset = open_paren->begin;
    JsToken token;
    if (!parse_parameters(lexer, true, &factory->arity)
        || !expect_token(lexer, "{", &token)) return false;
    size_t braces = 1;
    uint8_t meta_state = 0;
    while (braces != 0) {
        if (!lexer_next(lexer, &token) || token.kind == JS_TOKEN_EOF) {
            return false;
        }
        if (uses_import_meta != NULL && !*uses_import_meta) {
            if (meta_state == 2 && token.kind == JS_TOKEN_IDENTIFIER
                && bytes_equal(lexer->source, &token, "meta")) {
                *uses_import_meta = true;
            } else if (meta_state == 1 && token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(lexer->source, &token, '.')) {
                meta_state = 2;
            } else if (token.kind == JS_TOKEN_IDENTIFIER
                       && bytes_equal(lexer->source, &token, "import")) {
                meta_state = 1;
            } else {
                meta_state = 0;
            }
        }
        if (token.kind != JS_TOKEN_PUNCTUATOR) continue;
        if (token_is(lexer->source, &token, '{')) braces++;
        else if (token_is(lexer->source, &token, '}')) braces--;
    }
    factory->source_length = token.end - factory->source_offset;
    return factory->source_length != 0;
}

static bool parse_chunk_ids(JsLexer *lexer)
{
    bool saw_id = false;
    bool expect_id = true;
    for (;;) {
        JsToken token;
        if (!lexer_next(lexer, &token)) return false;
        if (token_is(lexer->source, &token, ']')) {
            return saw_id && !expect_id;
        }
        if (expect_id) {
            if (token.kind != JS_TOKEN_NUMBER && token.kind != JS_TOKEN_STRING) {
                return false;
            }
            saw_id = true;
            expect_id = false;
        } else {
            if (!token_is(lexer->source, &token, ',')) return false;
            expect_id = true;
        }
    }
}

static bool parse_factory_object(JsLexer *lexer, bool module,
                                 ScriptLazyWebpackPlan *plan)
{
    bool saw_factory = false;
    for (;;) {
        JsToken key;
        if (!lexer_next(lexer, &key)) return false;
        if (token_is(lexer->source, &key, '}')) return saw_factory;
        /* Skip `async` method shorthand (e.g. `async 123(e,t,r){...}`) while
           still deferring the rest of the factory table. */
        bool is_async_method = false;
        JsToken punct;
        if (key.kind == JS_TOKEN_IDENTIFIER
            && bytes_equal(lexer->source, &key, "async")) {
            JsLexer saved = *lexer;
            JsToken after_async;
            if (!lexer_next(lexer, &after_async)) return false;
            if (token_is(lexer->source, &after_async, ':')
                || token_is(lexer->source, &after_async, '(')) {
                punct = after_async;
            } else {
                is_async_method = true;
                key = after_async;
                if (!lexer_next(lexer, &punct)) return false;
            }
            (void) saved;
        } else {
            if (!lexer_next(lexer, &punct)) return false;
        }
        size_t key_offset = key.begin;
        size_t key_length = key.end - key.begin;
        if (key.kind == JS_TOKEN_STRING) {
            if (key_length <= 2u
                || memchr(lexer->source + key.begin + 1u, '\\',
                          key_length - 2u) != NULL) return false;
            key_offset = key.begin + 1u;
            key_length = key_length - 2u;
        } else if (key.kind != JS_TOKEN_NUMBER
                   && key.kind != JS_TOKEN_IDENTIFIER) {
            return false;
        }
        JsToken separator;
        if (is_async_method) {
            if (!token_is(lexer->source, &punct, '(')) return false;
            if (!skip_balanced_item(lexer, &punct, '}', &separator))
                return false;
            if (token_is(lexer->source, &separator, '}')) return saw_factory;
            continue;
        }
        ScriptLazyFactory factory;
        bool uses_import_meta = false;
        if (token_is(lexer->source, &punct, ':')) {
            JsToken first;
            if (!lexer_next(lexer, &first)) return false;
            if (first.kind == JS_TOKEN_IDENTIFIER
                && bytes_equal(lexer->source, &first, "async")) {
                if (!skip_balanced_item(lexer, &first, '}', &separator))
                    return false;
                if (token_is(lexer->source, &separator, '}'))
                    return saw_factory;
                continue;
            }
            if (!parse_factory(lexer, &first, &factory,
                               module ? &uses_import_meta : NULL)) return false;
        } else if (token_is(lexer->source, &punct, '(')) {
            if (!parse_method_factory(lexer, &punct, &factory,
                                      module ? &uses_import_meta : NULL)) {
                return false;
            }
        } else {
            return false;
        }
        /* Factories referencing `import.meta` must remain verbatim in the ES
           module envelope rather than compiling later in global mode. */
        if (!uses_import_meta) {
            if (!append_factory(plan, &factory)) return false;
            plan->factories[plan->factory_count - 1].key_offset = key_offset;
            plan->factories[plan->factory_count - 1].key_length = key_length;
            saw_factory = true;
        }
        if (!lexer_next(lexer, &separator)) return false;
        if (token_is(lexer->source, &separator, '}')) return saw_factory;
        if (!token_is(lexer->source, &separator, ',')) return false;
    }
}

/* Turbopack chunk array: `[chunkPathExpr, id1, [id2, ...], factory1, ...]`.
   Consecutive module IDs share the following factory; non-factory or async
   entries are validated as balanced expressions and left verbatim. */
static bool parse_turbopack_array(JsLexer *lexer, bool module,
                                  ScriptLazyWebpackPlan *plan)
{
    JsToken first, delim;
    if (!lexer_next(lexer, &first)) return false;
    if (token_is(lexer->source, &first, ']')) return false;
    /* First element: chunk path / currentScript expression. */
    if (!skip_balanced_item(lexer, &first, ']', &delim)) return false;
    if (token_is(lexer->source, &delim, ']')) return false;

    bool has_last_id = false;
    size_t last_id_offset = 0, last_id_length = 0;
    for (;;) {
        JsToken item;
        if (!lexer_next(lexer, &item)) return false;
        if (token_is(lexer->source, &item, ']')) break;
        /* Check if this element is a standalone module ID (number or simple
           string) immediately followed by ',' or ']'. */
        if (item.kind == JS_TOKEN_NUMBER || item.kind == JS_TOKEN_STRING) {
            JsLexer saved = *lexer;
            JsToken after;
            if (lexer_next(lexer, &after)
                && (token_is(lexer->source, &after, ',')
                    || token_is(lexer->source, &after, ']'))) {
                size_t k_off = item.begin;
                size_t k_len = item.end - item.begin;
                bool valid_id = true;
                if (item.kind == JS_TOKEN_STRING) {
                    if (k_len <= 2u
                        || memchr(lexer->source + item.begin + 1u, '\\',
                                  k_len - 2u) != NULL) {
                        valid_id = false;
                    } else {
                        k_off = item.begin + 1u;
                        k_len = k_len - 2u;
                    }
                }
                has_last_id = valid_id;
                last_id_offset = k_off;
                last_id_length = k_len;
                if (token_is(lexer->source, &after, ']')) break;
                continue;
            }
            *lexer = saved;
        }
        /* Check if this element is a deferrable factory preceded by an ID. */
        if (has_last_id
            && !(item.kind == JS_TOKEN_IDENTIFIER
                 && bytes_equal(lexer->source, &item, "async"))) {
            JsLexer saved = *lexer;
            ScriptLazyFactory factory;
            bool uses_import_meta = false;
            JsToken after;
            if (parse_factory(lexer, &item, &factory,
                              module ? &uses_import_meta : NULL)
                && lexer_next(lexer, &after)
                && (token_is(lexer->source, &after, ',')
                    || token_is(lexer->source, &after, ']'))) {
                if (!uses_import_meta) {
                    if (!append_factory(plan, &factory)) return false;
                    plan->factories[plan->factory_count - 1].key_offset =
                        last_id_offset;
                    plan->factories[plan->factory_count - 1].key_length =
                        last_id_length;
                }
                has_last_id = false;
                if (token_is(lexer->source, &after, ']')) break;
                continue;
            }
            *lexer = saved;
        }
        /* Any other element (e.g. async factory or chunk descriptor) stays
           verbatim in the registration envelope. */
        has_last_id = false;
        if (!skip_balanced_item(lexer, &item, ']', &delim)) return false;
        if (token_is(lexer->source, &delim, ']')) break;
    }
    if (plan->factory_count == 0) return false;
    plan->anonymous_names = true;
    if (!expect_token(lexer, ")", NULL)) return false;
    JsToken tail;
    if (!lexer_next(lexer, &tail)) return false;
    if (token_is(lexer->source, &tail, ';')) {
        if (!lexer_next(lexer, &tail)) return false;
    }
    return tail.kind == JS_TOKEN_EOF;
}

/* Rspack ESM chunk: optional `performance.mark("...");`, optional
   `export const __rspack_esm_ids=[...];`, then
   `export const __webpack_modules__={...};` with no `import` statements. */
static bool parse_rspack_esm_module(JsLexer *lexer, JsToken *token,
                                    ScriptLazyWebpackPlan *plan)
{
    const char *source = lexer->source;
    while (token->kind == JS_TOKEN_IDENTIFIER
           && bytes_equal(source, token, "performance")) {
        JsToken arg;
        if (!expect_token(lexer, ".", NULL)
            || !expect_token(lexer, "mark", NULL)
            || !expect_token(lexer, "(", NULL)
            || !lexer_next(lexer, &arg) || arg.kind != JS_TOKEN_STRING
            || !expect_token(lexer, ")", NULL)) return false;
        if (!lexer_next(lexer, token)) return false;
        if (token_is(source, token, ';')) {
            if (!lexer_next(lexer, token)) return false;
        }
    }
    if (token->kind != JS_TOKEN_IDENTIFIER
        || !bytes_equal(source, token, "export")) return false;
    bool saw_modules = false;
    for (int pass = 0; pass < 2 && !saw_modules; pass++) {
        JsToken decl, name;
        if (!lexer_next(lexer, &decl) || decl.kind != JS_TOKEN_IDENTIFIER
            || (!bytes_equal(source, &decl, "const")
                && !bytes_equal(source, &decl, "let")
                && !bytes_equal(source, &decl, "var"))
            || !lexer_next(lexer, &name) || name.kind != JS_TOKEN_IDENTIFIER
            || !expect_token(lexer, "=", NULL)) return false;
        if (bytes_equal(source, &name, "__rspack_esm_ids")) {
            if (!expect_token(lexer, "[", NULL)) return false;
            JsLexer saved = *lexer;
            JsToken close;
            if (lexer_next(lexer, &close) && token_is(source, &close, ']')) {
                /* empty id array */
            } else {
                *lexer = saved;
                if (!parse_chunk_ids(lexer)) return false;
            }
            if (!lexer_next(lexer, token)) return false;
            if (token_is(source, token, ';')) {
                if (!lexer_next(lexer, token)) return false;
            }
            if (token->kind != JS_TOKEN_IDENTIFIER
                || !bytes_equal(source, token, "export")) return false;
        } else if (bytes_equal(source, &name, "__webpack_modules__")) {
            if (!expect_token(lexer, "{", NULL)
                || !parse_factory_object(lexer, true, plan)) return false;
            saw_modules = true;
            if (!lexer_next(lexer, token)) return false;
            if (token_is(source, token, ';')) {
                if (!lexer_next(lexer, token)) return false;
            }
            return token->kind == JS_TOKEN_EOF;
        } else {
            return false;
        }
    }
    return false;
}

static bool parse_optional_runtime_and_tail(JsLexer *lexer, bool allow_more,
                                            bool *more_follows)
{
    if (more_follows != NULL) *more_follows = false;
    JsToken token;
    if (!lexer_next(lexer, &token)) return false;
    if (!token_is(lexer->source, &token, ']')) {
        if (!token_is(lexer->source, &token, ',')) return false;
        size_t round = 0, square = 0, curly = 0;
        bool saw_expression = false;
        for (;;) {
            if (!lexer_next(lexer, &token) || token.kind == JS_TOKEN_EOF) {
                return false;
            }
            if (token.kind != JS_TOKEN_PUNCTUATOR) {
                saw_expression = true;
                continue;
            }
            if (token_is(lexer->source, &token, '(') ) round++;
            else if (token_is(lexer->source, &token, '[')) square++;
            else if (token_is(lexer->source, &token, '{')) curly++;
            else if (token_is(lexer->source, &token, ')')) {
                if (round == 0) return false;
                round--;
            } else if (token_is(lexer->source, &token, '}')) {
                if (curly == 0) return false;
                curly--;
            } else if (token_is(lexer->source, &token, ']')) {
                if (square != 0) square--;
                else if (round == 0 && curly == 0) break;
                else return false;
            }
            saw_expression = true;
        }
        if (!saw_expression) return false;
    }
    if (!expect_token(lexer, ")", NULL)) return false;
    size_t after_call = lexer->offset;
    if (!lexer_next(lexer, &token)) return false;
    if (token_is(lexer->source, &token, ';')) {
        after_call = lexer->offset;
        if (!lexer_next(lexer, &token)) return false;
    }
    if (token.kind == JS_TOKEN_EOF) return true;
    if (!allow_more) return false;
    lexer->offset = after_call;
    lexer->expression_expected = true;
    if (more_follows != NULL) *more_follows = true;
    return true;
}

/* Parse a single `(root.name = root.name || []).push([[ids], {factories}[, rt]])`
   statement starting right after the opening `(`. */
static bool parse_webpack_push_after_lparen(
    JsLexer *lexer, bool module, const JsToken *expected_name,
    bool allow_any_name, JsToken *out_name, ScriptLazyWebpackPlan *plan,
    bool allow_more, bool *more_follows)
{
    const char *source = lexer->source;
    JsToken first_root, first_name, second_root, second_name;
    if (!lexer_next(lexer, &first_root)
        || !recognized_root(source, &first_root, module)
        || !expect_token(lexer, ".", NULL)
        || !lexer_next(lexer, &first_name)
        || first_name.kind != JS_TOKEN_IDENTIFIER
        || (!allow_any_name && !recognized_chunk_name(source, &first_name))
        || (expected_name != NULL
            && !tokens_equal(source, expected_name, &first_name))
        || !expect_token(lexer, "=", NULL)
        || !lexer_next(lexer, &second_root)
        || !recognized_root(source, &second_root, module)
        || !expect_token(lexer, ".", NULL)
        || !lexer_next(lexer, &second_name)
        || !tokens_equal(source, &first_root, &second_root)
        || !tokens_equal(source, &first_name, &second_name)) return false;
    if (out_name != NULL) *out_name = first_name;
    return expect_token(lexer, "||", NULL)
        && expect_token(lexer, "[", NULL)
        && expect_token(lexer, "]", NULL)
        && expect_token(lexer, ")", NULL)
        && expect_token(lexer, ".", NULL)
        && expect_token(lexer, "push", NULL)
        && expect_token(lexer, "(", NULL)
        && expect_token(lexer, "[", NULL)
        && expect_token(lexer, "[", NULL)
        && parse_chunk_ids(lexer)
        && expect_token(lexer, ",", NULL)
        && expect_token(lexer, "{", NULL)
        && parse_factory_object(lexer, module, plan)
        && parse_optional_runtime_and_tail(lexer, allow_more, more_follows);
}

/* Validate a bounded trailing epilogue after a multi-push classic bundle:
   delimiters must balance and depth 0 must contain no lexical (`let`/`const`/
   `class`/`function`) declarations that earlier factories could close over. */
static bool validate_bounded_multi_push_tail(JsLexer *lexer,
                                             const JsToken *first)
{
    static const size_t max_tail_bytes = 16u * 1024u;
    if (lexer->length < first->begin
        || lexer->length - first->begin > max_tail_bytes) return false;
    size_t round = 0, square = 0, curly = 0;
    JsToken token = *first;
    bool after_dot = false;
    while (token.kind != JS_TOKEN_EOF) {
        if (token.kind == JS_TOKEN_INVALID) return false;
        /* In classic global scripts, top-level `var` and `function` bind on
           the global object (visible to independently compiled factories);
           only top-level `let`/`const`/`class` create lexical bindings. */
        if (token.kind == JS_TOKEN_IDENTIFIER && !after_dot
            && round == 0 && square == 0 && curly == 0) {
            if (bytes_equal(lexer->source, &token, "let")
                || bytes_equal(lexer->source, &token, "const")
                || bytes_equal(lexer->source, &token, "class")) {
                return false;
            }
        }
        after_dot = token.kind == JS_TOKEN_PUNCTUATOR
            && (token_is(lexer->source, &token, '.')
                || bytes_equal(lexer->source, &token, "?."));
        if (token.kind == JS_TOKEN_PUNCTUATOR) {
            if (token_is(lexer->source, &token, '(')) round++;
            else if (token_is(lexer->source, &token, '[')) square++;
            else if (token_is(lexer->source, &token, '{')) curly++;
            else if (token_is(lexer->source, &token, ')')) {
                if (round == 0) return false;
                round--;
            } else if (token_is(lexer->source, &token, ']')) {
                if (square == 0) return false;
                square--;
            } else if (token_is(lexer->source, &token, '}')) {
                if (curly == 0) return false;
                curly--;
            }
        }
        if (!lexer_next(lexer, &token)) return false;
    }
    return round == 0 && square == 0 && curly == 0;
}

/* Skip a bounded leading global-array init (`window.modules=[];` or
   `var modules;`) in classic scripts before a multi-push Webpack bundle. */
static bool skip_classic_global_prelude(JsLexer *lexer, JsToken *token)
{
    const char *source = lexer->source;
    for (int step = 0; step < 4; step++) {
        if (token->end > 512u) break;
        if (token->kind == JS_TOKEN_STRING) {
            if (!expect_token(lexer, ";", NULL)
                || !lexer_next(lexer, token)) return false;
            continue;
        }
        if (token->kind == JS_TOKEN_IDENTIFIER
            && bytes_equal(source, token, "var")) {
            JsToken name;
            if (!lexer_next(lexer, &name) || name.kind != JS_TOKEN_IDENTIFIER
                || !expect_token(lexer, ";", NULL)
                || !lexer_next(lexer, token)) return false;
            continue;
        }
        if (recognized_root(source, token, false)) {
            JsToken prop;
            if (!expect_token(lexer, ".", NULL)
                || !lexer_next(lexer, &prop)
                || prop.kind != JS_TOKEN_IDENTIFIER
                || !expect_token(lexer, "=", NULL)
                || !expect_token(lexer, "[", NULL)
                || !expect_token(lexer, "]", NULL)
                || !expect_token(lexer, ";", NULL)
                || !lexer_next(lexer, token)) return false;
            continue;
        }
        break;
    }
    return true;
}

/* Skip balanced `{ ... }` starting right after `{`, bounded by `max_end`. */
static bool skip_bounded_braces(JsLexer *lexer, size_t max_end)
{
    size_t braces = 1;
    JsToken token;
    while (braces != 0) {
        if (!lexer_next(lexer, &token) || token.kind == JS_TOKEN_EOF
            || token.kind == JS_TOKEN_INVALID
            || token.end > max_end) return false;
        if (token.kind != JS_TOKEN_PUNCTUATOR) continue;
        if (token_is(lexer->source, &token, '{')) braces++;
        else if (token_is(lexer->source, &token, '}')) braces--;
    }
    return true;
}

/* Parse a Webpack 4 module array `[fn0, , fn2, ...]` passed to an IIFE
   bootstrap. Holes and non-factory/async entries stay verbatim. */
static bool parse_factory_array(JsLexer *lexer, ScriptLazyWebpackPlan *plan)
{
    for (;;) {
        JsToken item;
        if (!lexer_next(lexer, &item)) return false;
        if (token_is(lexer->source, &item, ']')) break;
        if (token_is(lexer->source, &item, ',')) continue; /* sparse hole */
        if (!(item.kind == JS_TOKEN_IDENTIFIER
              && bytes_equal(lexer->source, &item, "async"))) {
            JsLexer saved = *lexer;
            ScriptLazyFactory factory;
            JsToken after;
            if (parse_factory(lexer, &item, &factory, NULL)
                && lexer_next(lexer, &after)
                && (token_is(lexer->source, &after, ',')
                    || token_is(lexer->source, &after, ']'))) {
                if (!append_factory(plan, &factory)) return false;
                plan->factories[plan->factory_count - 1].key_offset =
                    factory.source_offset;
                plan->factories[plan->factory_count - 1].key_length = 0;
                if (token_is(lexer->source, &after, ']')) break;
                continue;
            }
            *lexer = saved;
        }
        JsToken delim;
        if (!skip_balanced_item(lexer, &item, ']', &delim)) return false;
        if (token_is(lexer->source, &delim, ']')) break;
    }
    if (plan->factory_count == 0) return false;
    plan->anonymous_names = true;
    return true;
}

#define WEBPACK5_MAX_OUTER_BINDINGS 64u

typedef struct {
    const char *names[WEBPACK5_MAX_OUTER_BINDINGS];
    size_t lengths[WEBPACK5_MAX_OUTER_BINDINGS];
    size_t count;
} Webpack5OuterBindings;

static bool webpack5_outer_add(Webpack5OuterBindings *bindings,
                               const char *name, size_t length)
{
    if (name == NULL || length == 0) return true;
    for (size_t i = 0; i < bindings->count; i++) {
        if (bindings->lengths[i] == length
            && memcmp(bindings->names[i], name, length) == 0) {
            return true;
        }
    }
    if (bindings->count >= WEBPACK5_MAX_OUTER_BINDINGS) return false;
    bindings->names[bindings->count] = name;
    bindings->lengths[bindings->count] = length;
    bindings->count++;
    return true;
}

static int webpack5_outer_find(const Webpack5OuterBindings *bindings,
                               const char *name, size_t length)
{
    for (size_t i = 0; i < bindings->count; i++) {
        if (bindings->lengths[i] == length
            && memcmp(bindings->names[i], name, length) == 0) {
            return (int) i;
        }
    }
    return -1;
}

static bool webpack5_is_decl_keyword(const char *source, const JsToken *token)
{
    return token->kind == JS_TOKEN_IDENTIFIER
        && (bytes_equal(source, token, "var")
            || bytes_equal(source, token, "let")
            || bytes_equal(source, token, "const"));
}

/* Scan the Webpack 5 IIFE tail (from right after the module map `}` through
   the IIFE's closing `}`) to:
   1. Verify `<req>.m = <map_ident>` appears as actual tokens (not inside
      comments or strings).
   2. Reject `eval` or `with` anywhere in the outer IIFE tail.
   3. Collect every identifier declared in the outer IIFE scope (including
      trailing comma-declarators after `<map> = { ... }` and hoisted `var`,
      `let`, `const`, `function`, and `class` bindings). If destructuring or
      too many outer bindings appear, fail closed so ordinary compilation
      preserves closures. */
static bool webpack5_analyze_tail(const char *source, size_t tail_start,
                                  size_t tail_end,
                                  const char *map_name, size_t map_name_length,
                                  Webpack5OuterBindings *bindings)
{
    if (source == NULL || tail_end <= tail_start || map_name == NULL
        || map_name_length == 0) return false;
    size_t work = (tail_end - tail_start) + 64u;
    JsLexer lex = {
        .source = source + tail_start,
        .length = tail_end - tail_start,
        .offset = 0,
        .work_remaining = &work,
        .expression_expected = true
    };
    const char *tsrc = lex.source;
    /* Right after `<map> = { ... }`, additional comma-separated declarators
       in the same outer `var/let/const` statement may follow before `;`. */
    bool in_decl = true;
    bool expect_decl_name = false;
    size_t decl_round = 0, decl_square = 0, decl_curly = 0;
    size_t round = 0, square = 0, curly = 0;
    bool after_dot = false;
    bool saw_dot_m = false;
    bool saw_dot_m_eq = false;
    bool binds_map = false;
    JsToken token;
    while (lexer_next(&lex, &token)) {
        if (token.kind == JS_TOKEN_INVALID) return false;
        if (token.kind == JS_TOKEN_EOF) break;
        if (saw_dot_m_eq) {
            saw_dot_m_eq = false;
            if (token.kind == JS_TOKEN_IDENTIFIER
                && (token.end - token.begin) == map_name_length
                && memcmp(tsrc + token.begin, map_name, map_name_length) == 0) {
                binds_map = true;
            }
        } else if (saw_dot_m) {
            saw_dot_m = false;
            if (token.kind == JS_TOKEN_PUNCTUATOR
                && bytes_equal(tsrc, &token, "=")) {
                saw_dot_m_eq = true;
            }
        }
        if (token.kind == JS_TOKEN_IDENTIFIER && !after_dot) {
            if (bytes_equal(tsrc, &token, "eval")
                || bytes_equal(tsrc, &token, "with")) {
                return false;
            }
        }
        if (after_dot && token.kind == JS_TOKEN_IDENTIFIER
            && bytes_equal(tsrc, &token, "m")) {
            saw_dot_m = true;
        }
        if (in_decl && round == decl_round && square == decl_square
            && curly == decl_curly) {
            if (expect_decl_name) {
                if (token.kind == JS_TOKEN_IDENTIFIER) {
                    if (!webpack5_outer_add(
                            bindings, tsrc + token.begin,
                            token.end - token.begin)) return false;
                    expect_decl_name = false;
                } else {
                    /* Destructuring or unexpected declarator: fail closed. */
                    return false;
                }
            } else if (token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(tsrc, &token, ',')) {
                expect_decl_name = true;
            } else if (token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(tsrc, &token, ';')) {
                in_decl = false;
            }
        }
        if (token.kind == JS_TOKEN_IDENTIFIER && !after_dot
            && round == 0 && square == 0) {
            if (bytes_equal(tsrc, &token, "function")) {
                JsLexer peek_lex = lex;
                JsToken next;
                if (!lexer_next(&peek_lex, &next)) return false;
                if (token_is(tsrc, &next, '*')) {
                    if (!lexer_next(&peek_lex, &next)) return false;
                }
                if (next.kind == JS_TOKEN_IDENTIFIER) {
                    if (curly == 0
                        && !webpack5_outer_add(
                               bindings, tsrc + next.begin,
                               next.end - next.begin)) return false;
                }
                /* Advance past the function's parameter list and body so
                   inner locals aren't confused with outer IIFE bindings. */
                while (next.kind != JS_TOKEN_EOF && !token_is(tsrc, &next, '{')) {
                    if (next.kind == JS_TOKEN_INVALID) return false;
                    if (!lexer_next(&peek_lex, &next)) return false;
                }
                if (!token_is(tsrc, &next, '{')) return false;
                if (!skip_bounded_braces(&peek_lex, lex.length)) return false;
                lex = peek_lex;
                after_dot = false;
                continue;
            }
            if (curly == 0 && bytes_equal(tsrc, &token, "class")) {
                JsLexer peek_lex = lex;
                JsToken next;
                if (lexer_next(&peek_lex, &next)
                    && next.kind == JS_TOKEN_IDENTIFIER) {
                    if (!webpack5_outer_add(
                            bindings, tsrc + next.begin,
                            next.end - next.begin)) return false;
                }
            }
            if (bytes_equal(tsrc, &token, "var")
                || (curly == 0 && webpack5_is_decl_keyword(tsrc, &token))) {
                in_decl = true;
                expect_decl_name = true;
                decl_round = round;
                decl_square = square;
                decl_curly = curly;
                after_dot = false;
                continue;
            }
        }
        if (token.kind == JS_TOKEN_PUNCTUATOR) {
            if (token_is(tsrc, &token, '(')) round++;
            else if (token_is(tsrc, &token, ')')) {
                if (round > 0) round--;
            } else if (token_is(tsrc, &token, '[')) square++;
            else if (token_is(tsrc, &token, ']')) {
                if (square > 0) square--;
            } else if (token_is(tsrc, &token, '{')) curly++;
            else if (token_is(tsrc, &token, '}')) {
                if (curly == 0) break; /* Closing brace of outer IIFE. */
                curly--;
                if (in_decl && curly < decl_curly) {
                    in_decl = false;
                    expect_decl_name = false;
                }
            }
            after_dot = token_is(tsrc, &token, '.');
        } else {
            after_dot = false;
        }
    }
    return binds_map;
}

/* Prove that a single Webpack 5 factory does not reference any unshadowed
   binding from its enclosing IIFE. Any factory that captures an outer binding,
   uses `eval`/`with`, or exceeds bounded scope depth returns false so it stays
   verbatim inside the IIFE instead of being compiled in global scope. */
static bool webpack5_factory_lexically_independent(
    const char *source, const ScriptLazyFactory *factory,
    const Webpack5OuterBindings *outer)
{
    if (source == NULL || factory == NULL || outer == NULL) return false;
    size_t hdr_work = factory->source_length + 64u;
    JsLexer lex = {
        .source = source + factory->source_offset,
        .length = factory->source_length,
        .offset = 0,
        .work_remaining = &hdr_work,
        .expression_expected = true
    };
    const char *fsrc = lex.source;
    JsToken token;
    if (!lexer_next(&lex, &token)) return false;
    uint64_t root_shadow = 0;
    bool is_arrow = false;
    if (token.kind == JS_TOKEN_IDENTIFIER
        && bytes_equal(fsrc, &token, "function")) {
        if (!lexer_next(&lex, &token)) return false;
        if (token_is(fsrc, &token, '*')) {
            if (!lexer_next(&lex, &token)) return false;
        }
        if (token.kind == JS_TOKEN_IDENTIFIER) {
            int idx = webpack5_outer_find(
                outer, fsrc + token.begin, token.end - token.begin);
            if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
            if (!lexer_next(&lex, &token)) return false;
        }
        if (!token_is(fsrc, &token, '(')) return false;
        for (;;) {
            if (!lexer_next(&lex, &token)) return false;
            if (token_is(fsrc, &token, ')')) break;
            if (token_is(fsrc, &token, ',')) continue;
            if (token.kind == JS_TOKEN_PUNCTUATOR
                && bytes_equal(fsrc, &token, "...")) {
                if (!lexer_next(&lex, &token)) return false;
            }
            if (token.kind != JS_TOKEN_IDENTIFIER) return false;
            int idx = webpack5_outer_find(
                outer, fsrc + token.begin, token.end - token.begin);
            if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
        }
        if (!expect_token(&lex, "{", NULL)) return false;
    } else {
        is_arrow = true;
        if (token_is(fsrc, &token, '(')) {
            for (;;) {
                if (!lexer_next(&lex, &token)) return false;
                if (token_is(fsrc, &token, ')')) break;
                if (token_is(fsrc, &token, ',')) continue;
                if (token.kind == JS_TOKEN_PUNCTUATOR
                    && bytes_equal(fsrc, &token, "...")) {
                    if (!lexer_next(&lex, &token)) return false;
                }
                if (token.kind != JS_TOKEN_IDENTIFIER) return false;
                int idx = webpack5_outer_find(
                    outer, fsrc + token.begin, token.end - token.begin);
                if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
            }
        } else if (token.kind == JS_TOKEN_IDENTIFIER) {
            int idx = webpack5_outer_find(
                outer, fsrc + token.begin, token.end - token.begin);
            if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
        } else {
            return false;
        }
        if (!expect_token(&lex, "=>", NULL)) return false;
        if (!expect_token(&lex, "{", NULL)) return false;
    }
    size_t body_start = lex.offset;

    /* Pass 1: collect factory-function-level hoisted `var` and `function`
       bindings plus factory-body-level (brace-depth 0) `let`/`const`/`class`. */
    {
        size_t scan_work = lex.length * 2u + 64u;
        JsLexer scan = {
            .source = fsrc,
            .length = lex.length,
            .offset = body_start,
            .work_remaining = &scan_work,
            .expression_expected = true
        };
        size_t round = 0, square = 0, curly = 0;
        bool after_dot = false;
        bool in_decl = false;
        bool expect_name = false;
        size_t decl_round = 0, decl_square = 0, decl_curly = 0;
        while (lexer_next(&scan, &token)) {
            if (token.kind == JS_TOKEN_INVALID) return false;
            if (token.kind == JS_TOKEN_EOF) break;
            if (in_decl && round == decl_round && square == decl_square
                && curly == decl_curly) {
                if (expect_name) {
                    if (token.kind == JS_TOKEN_IDENTIFIER) {
                        int idx = webpack5_outer_find(
                            outer, fsrc + token.begin, token.end - token.begin);
                        if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
                        expect_name = false;
                    } else {
                        in_decl = false;
                        expect_name = false;
                    }
                } else if (token.kind == JS_TOKEN_PUNCTUATOR
                           && token_is(fsrc, &token, ',')) {
                    expect_name = true;
                } else if (token.kind == JS_TOKEN_PUNCTUATOR
                           && token_is(fsrc, &token, ';')) {
                    in_decl = false;
                }
            }
            if (token.kind == JS_TOKEN_IDENTIFIER && !after_dot) {
                if (bytes_equal(fsrc, &token, "function")) {
                    JsToken next;
                    if (!lexer_next(&scan, &next)) return false;
                    if (token_is(fsrc, &next, '*')) {
                        if (!lexer_next(&scan, &next)) return false;
                    }
                    if (next.kind == JS_TOKEN_IDENTIFIER
                        && round == 0 && square == 0 && curly == 0) {
                        int idx = webpack5_outer_find(
                            outer, fsrc + next.begin, next.end - next.begin);
                        if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
                    }
                    while (next.kind != JS_TOKEN_EOF
                           && !token_is(fsrc, &next, '{')) {
                        if (next.kind == JS_TOKEN_INVALID) return false;
                        if (!lexer_next(&scan, &next)) return false;
                    }
                    if (!token_is(fsrc, &next, '{')
                        || !skip_bounded_braces(&scan, scan.length)) return false;
                    after_dot = false;
                    continue;
                }
                if (curly == 0 && round == 0 && square == 0
                    && bytes_equal(fsrc, &token, "class")) {
                    JsLexer peek = scan;
                    JsToken next;
                    if (lexer_next(&peek, &next)
                        && next.kind == JS_TOKEN_IDENTIFIER) {
                        int idx = webpack5_outer_find(
                            outer, fsrc + next.begin, next.end - next.begin);
                        if (idx >= 0) root_shadow |= UINT64_C(1) << (unsigned) idx;
                    }
                }
                if (bytes_equal(fsrc, &token, "var")
                    || (curly == 0 && round == 0 && square == 0
                        && webpack5_is_decl_keyword(fsrc, &token))) {
                    in_decl = true;
                    expect_name = true;
                    decl_round = round;
                    decl_square = square;
                    decl_curly = curly;
                    after_dot = false;
                    continue;
                }
            }
            if (token.kind == JS_TOKEN_PUNCTUATOR) {
                if (token_is(fsrc, &token, '(')) round++;
                else if (token_is(fsrc, &token, ')')) {
                    if (round > 0) round--;
                } else if (token_is(fsrc, &token, '[')) square++;
                else if (token_is(fsrc, &token, ']')) {
                    if (square > 0) square--;
                } else if (token_is(fsrc, &token, '{')) curly++;
                else if (token_is(fsrc, &token, '}')) {
                    if (curly == 0) break;
                    curly--;
                    if (in_decl && curly < decl_curly) {
                        in_decl = false;
                        expect_name = false;
                    }
                }
                after_dot = token_is(fsrc, &token, '.');
            } else {
                after_dot = false;
            }
        }
    }

    /* Pass 2: verify no identifier in the factory body references an
       unshadowed outer IIFE binding (nor `eval`/`with`, nor `arguments`/
       `new.target` in an arrow factory). */
    size_t check_work = lex.length * 2u + 64u;
    JsLexer check = {
        .source = fsrc,
        .length = lex.length,
        .offset = body_start,
        .work_remaining = &check_work,
        .expression_expected = true
    };
    uint64_t scope_stack[32];
    size_t scope_depth = 0;
    scope_stack[0] = root_shadow;
    uint64_t pending_block_shadow = 0;
    bool after_dot = false;
    bool prev_open_or_comma = true;
    bool after_new = false;
    bool in_local_decl = false;
    bool expect_local_name = false;
    size_t local_decl_depth = 0;
    size_t round = 0, square = 0;
    size_t local_decl_round = 0, local_decl_square = 0;
    while (lexer_next(&check, &token)) {
        if (token.kind == JS_TOKEN_INVALID) return false;
        if (token.kind == JS_TOKEN_EOF) break;
        if (in_local_decl && scope_depth == local_decl_depth
            && round == local_decl_round && square == local_decl_square) {
            if (expect_local_name) {
                if (token.kind == JS_TOKEN_IDENTIFIER) {
                    int idx = webpack5_outer_find(
                        outer, fsrc + token.begin, token.end - token.begin);
                    if (idx >= 0) {
                        scope_stack[scope_depth] |= UINT64_C(1) << (unsigned) idx;
                    }
                    expect_local_name = false;
                    after_dot = false;
                    prev_open_or_comma = false;
                    after_new = false;
                    continue;
                }
                in_local_decl = false;
                expect_local_name = false;
            } else if (token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(fsrc, &token, ',')) {
                expect_local_name = true;
            } else if (token.kind == JS_TOKEN_PUNCTUATOR
                       && token_is(fsrc, &token, ';')) {
                in_local_decl = false;
            }
        }
        if (token.kind == JS_TOKEN_IDENTIFIER && !after_dot) {
            if (bytes_equal(fsrc, &token, "eval")
                || bytes_equal(fsrc, &token, "with")) {
                return false;
            }
            if (is_arrow && scope_depth == 0
                && bytes_equal(fsrc, &token, "arguments")) {
                return false;
            }
            if (bytes_equal(fsrc, &token, "function")) {
                /* Collect inner function name & simple parameters into the
                   scope of its upcoming `{ ... }` block. */
                JsToken next;
                if (!lexer_next(&check, &next)) return false;
                if (token_is(fsrc, &next, '*')) {
                    if (!lexer_next(&check, &next)) return false;
                }
                if (next.kind == JS_TOKEN_IDENTIFIER) {
                    int idx = webpack5_outer_find(
                        outer, fsrc + next.begin, next.end - next.begin);
                    if (idx >= 0) {
                        pending_block_shadow |= UINT64_C(1) << (unsigned) idx;
                    }
                    if (!lexer_next(&check, &next)) return false;
                }
                if (token_is(fsrc, &next, '(')) {
                    size_t p_depth = 1;
                    while (p_depth != 0 && lexer_next(&check, &next)) {
                        if (next.kind == JS_TOKEN_INVALID
                            || next.kind == JS_TOKEN_EOF) return false;
                        if (token_is(fsrc, &next, '(')) return false;
                        if (token_is(fsrc, &next, ')')) {
                            p_depth--;
                        } else if (next.kind == JS_TOKEN_IDENTIFIER) {
                            int idx = webpack5_outer_find(
                                outer, fsrc + next.begin,
                                next.end - next.begin);
                            if (idx >= 0) {
                                pending_block_shadow |=
                                    UINT64_C(1) << (unsigned) idx;
                            }
                        } else if (!token_is(fsrc, &next, ',')
                                   && !bytes_equal(fsrc, &next, "...")) {
                            /* Default or destructured parameter could
                               reference an outer binding; keep verbatim. */
                            return false;
                        }
                    }
                }
                after_dot = false;
                prev_open_or_comma = false;
                after_new = false;
                continue;
            }
            if (bytes_equal(fsrc, &token, "catch")) {
                JsLexer peek = check;
                JsToken next;
                if (lexer_next(&peek, &next) && token_is(fsrc, &next, '(')) {
                    JsToken param, close;
                    if (lexer_next(&peek, &param)
                        && param.kind == JS_TOKEN_IDENTIFIER
                        && lexer_next(&peek, &close)
                        && token_is(fsrc, &close, ')')) {
                        int idx = webpack5_outer_find(
                            outer, fsrc + param.begin, param.end - param.begin);
                        if (idx >= 0) {
                            pending_block_shadow |= UINT64_C(1) << (unsigned) idx;
                        }
                        check = peek;
                    }
                }
                after_dot = false;
                prev_open_or_comma = false;
                after_new = false;
                continue;
            }
            if (round == 0 && square == 0
                && webpack5_is_decl_keyword(fsrc, &token)) {
                in_local_decl = true;
                expect_local_name = true;
                local_decl_depth = scope_depth;
                local_decl_round = round;
                local_decl_square = square;
                after_dot = false;
                prev_open_or_comma = false;
                after_new = false;
                continue;
            }
            int idx = webpack5_outer_find(
                outer, fsrc + token.begin, token.end - token.begin);
            if (idx >= 0
                && (scope_stack[scope_depth]
                    & (UINT64_C(1) << (unsigned) idx)) == 0) {
                /* Skip plain object-literal property keys `{ key: val }` or
                   `, key: val` (never a variable reference). */
                bool is_prop_key = false;
                if (prev_open_or_comma) {
                    JsLexer peek = check;
                    JsToken next;
                    if (lexer_next(&peek, &next)
                        && token_is(fsrc, &next, ':')) {
                        is_prop_key = true;
                    }
                }
                if (!is_prop_key) return false;
            }
            after_new = bytes_equal(fsrc, &token, "new");
            after_dot = false;
            prev_open_or_comma = false;
            continue;
        }
        if (after_dot && after_new && is_arrow && scope_depth == 0
            && token.kind == JS_TOKEN_IDENTIFIER
            && bytes_equal(fsrc, &token, "target")) {
            return false;
        }
        if (token.kind == JS_TOKEN_PUNCTUATOR) {
            if (token_is(fsrc, &token, '(')) round++;
            else if (token_is(fsrc, &token, ')')) {
                if (round > 0) round--;
            } else if (token_is(fsrc, &token, '[')) square++;
            else if (token_is(fsrc, &token, ']')) {
                if (square > 0) square--;
            } else if (token_is(fsrc, &token, '{')) {
                if (scope_depth + 1u >= 32u) return false;
                uint64_t inherited = scope_stack[scope_depth]
                    | pending_block_shadow;
                pending_block_shadow = 0;
                scope_stack[++scope_depth] = inherited;
            } else if (token_is(fsrc, &token, '}')) {
                pending_block_shadow = 0;
                if (scope_depth == 0) break;
                scope_depth--;
                if (in_local_decl && scope_depth < local_decl_depth) {
                    in_local_decl = false;
                    expect_local_name = false;
                }
            }
            after_dot = token_is(fsrc, &token, '.');
            prev_open_or_comma = token_is(fsrc, &token, '{')
                || token_is(fsrc, &token, ',');
            if (!after_dot) after_new = false;
        } else {
            after_dot = false;
            prev_open_or_comma = false;
            after_new = false;
        }
    }
    return true;
}

/* Parse a standalone Webpack 5 IIFE entry bundle:
   `!function(){ ["use strict";] var [e,t,...] o = { <factories> } [, ...];
    ... <= 64 KiB runtime binding <req>.m = o ... }();`
   starting right after `function` (or `(` for arrow IIFEs).
   Every extracted factory is verified lexically independent of the outer IIFE
   bindings; any factory that may capture an outer binding stays verbatim. */
static bool parse_webpack5_iife_body(JsLexer *lexer, bool fn_wrapped_in_paren,
                                     size_t outer_parens,
                                     ScriptLazyWebpackPlan *plan)
{
    static const size_t max_runtime_tail_bytes = 64u * 1024u;
    const char *source = lexer->source;
    if (!expect_token(lexer, "(", NULL)
        || !expect_token(lexer, ")", NULL)
        || !expect_token(lexer, "{", NULL)) return false;
    JsToken token;
    if (!lexer_next(lexer, &token)) return false;
    while (token.kind == JS_TOKEN_STRING) {
        if (bytes_equal(source, &token, "\"use strict\"")
            || bytes_equal(source, &token, "'use strict'")) {
            plan->strict_mode = true;
        }
        if (!expect_token(lexer, ";", NULL)
            || !lexer_next(lexer, &token)) return false;
    }
    if (!webpack5_is_decl_keyword(source, &token)) return false;
    /* Allow 0..24 uninitialized hoisted identifiers before `<map> = {`. */
    Webpack5OuterBindings outer_bindings = {0};
    JsToken map_ident = {0};
    bool found_map = false;
    for (unsigned decls = 0; decls < 25u; decls++) {
        JsToken ident, sep;
        if (!lexer_next(lexer, &ident) || ident.kind != JS_TOKEN_IDENTIFIER)
            return false;
        if (!webpack5_outer_add(
                &outer_bindings, source + ident.begin,
                ident.end - ident.begin)) return false;
        if (!lexer_next(lexer, &sep)) return false;
        if (token_is(source, &sep, ',')) continue;
        if (token_is(source, &sep, '=')) {
            map_ident = ident;
            found_map = true;
            break;
        }
        return false;
    }
    if (!found_map || !expect_token(lexer, "{", NULL)) return false;
    if (!parse_factory_object(lexer, false, plan)) return false;
    size_t tail_start = lexer->offset;
    if (!skip_bounded_braces(lexer, tail_start + max_runtime_tail_bytes))
        return false;
    size_t tail_end = lexer->offset;
    if (tail_end <= tail_start
        || !webpack5_analyze_tail(
               source, tail_start, tail_end,
               source + map_ident.begin, map_ident.end - map_ident.begin,
               &outer_bindings)) {
        return false;
    }
    if (fn_wrapped_in_paren) {
        if (!expect_token(lexer, ")", NULL)) return false;
        if (!expect_token(lexer, "(", NULL)
            || !expect_token(lexer, ")", NULL)) return false;
        for (size_t i = 1; i < outer_parens; i++) {
            if (!expect_token(lexer, ")", NULL)) return false;
        }
    } else {
        if (!expect_token(lexer, "(", NULL)
            || !expect_token(lexer, ")", NULL)) return false;
        for (size_t i = 0; i < outer_parens; i++) {
            if (!expect_token(lexer, ")", NULL)) return false;
        }
    }
    JsToken tail;
    if (!lexer_next(lexer, &tail)) return false;
    if (token_is(source, &tail, ';')) {
        if (!lexer_next(lexer, &tail)) return false;
    }
    if (tail.kind != JS_TOKEN_EOF) return false;
    size_t kept = 0;
    for (size_t i = 0; i < plan->factory_count; i++) {
        if (webpack5_factory_lexically_independent(
                source, &plan->factories[i], &outer_bindings)) {
            if (kept != i) plan->factories[kept] = plan->factories[i];
            kept++;
        }
    }
    plan->factory_count = kept;
    return kept != 0;
}

/* Parse a Webpack 4 IIFE bootstrap:
   `function(t){ ... <= 8 KiB ... }([factories...]|{factories...})`
   starting right after the `function` keyword (and optional outer `(`). */
static bool parse_webpack_iife_body(JsLexer *lexer, bool fn_wrapped_in_paren,
                                    ScriptLazyWebpackPlan *plan)
{
    static const size_t max_bootstrap_bytes = 8u * 1024u;
    size_t start = lexer->offset;
    uint8_t arity = 0;
    if (!expect_token(lexer, "(", NULL)
        || !parse_parameters(lexer, true, &arity) || arity != 1u
        || !expect_token(lexer, "{", NULL)
        || !skip_bounded_braces(lexer, start + max_bootstrap_bytes)) {
        return false;
    }
    if (fn_wrapped_in_paren && !expect_token(lexer, ")", NULL)) return false;
    if (!expect_token(lexer, "(", NULL)) return false;
    JsToken open;
    if (!lexer_next(lexer, &open)) return false;
    if (token_is(lexer->source, &open, '[')) {
        if (!parse_factory_array(lexer, plan)) return false;
    } else if (token_is(lexer->source, &open, '{')) {
        if (!parse_factory_object(lexer, false, plan)) return false;
    } else {
        return false;
    }
    return expect_token(lexer, ")", NULL);
}

/* Parse either a standalone Webpack 4 IIFE (`!function(t){...}([...]);` or
   `(function(t){...}([...]));`) or a Webpack 4 UMD wrapper
   (`!function(t,e){...}(root,(function(){return function(t){...}([...])}));`).
   The factory table sits outside the bootstrap function body, and the UMD
   factory wrapper takes 0 parameters and declares no bindings before `return`,
   so factories have zero outer lexical bindings. */
static bool parse_webpack_umd_or_iife(JsLexer *lexer, const JsToken *first,
                                      ScriptLazyWebpackPlan *plan)
{
    const char *source = lexer->source;
    JsToken token = *first;
    size_t outer_parens = 0;
    bool saw_bang = false;
    if (token_is(source, &token, '!')) {
        saw_bang = true;
        if (!lexer_next(lexer, &token)) return false;
    }
    while (token_is(source, &token, '(')) {
        outer_parens++;
        if (outer_parens > 2u || !lexer_next(lexer, &token)) return false;
    }
    if (!saw_bang && outer_parens == 0) return false;
    if (token.kind != JS_TOKEN_IDENTIFIER
        || !bytes_equal(source, &token, "function")) return false;

    /* Try standalone Webpack 4 IIFE first. */
    {
        JsLexer saved = *lexer;
        bool fn_paren = outer_parens > 0;
        if (parse_webpack_iife_body(lexer, false, plan)) {
            for (size_t i = 0; i < outer_parens; i++) {
                if (!expect_token(lexer, ")", NULL)) goto try_umd;
            }
            JsToken tail;
            if (lexer_next(lexer, &tail)
                && (tail.kind == JS_TOKEN_EOF
                    || (token_is(source, &tail, ';')
                        && lexer_next(lexer, &tail)
                        && tail.kind == JS_TOKEN_EOF))) {
                return true;
            }
        }
    try_umd:
        /* Reset plan factories if partial work happened. */
        if (plan->factory_count != 0) {
            Budget *b = plan->budget;
            bool strict = plan->strict_mode;
            script_lazy_webpack_plan_destroy(plan);
            plan->budget = b;
            plan->strict_mode = strict;
        }
        *lexer = saved;
        if (fn_paren && parse_webpack_iife_body(lexer, true, plan)) {
            for (size_t i = 1; i < outer_parens; i++) {
                if (!expect_token(lexer, ")", NULL)) goto do_umd;
            }
            JsToken tail;
            if (lexer_next(lexer, &tail)
                && (tail.kind == JS_TOKEN_EOF
                    || (token_is(source, &tail, ';')
                        && lexer_next(lexer, &tail)
                        && tail.kind == JS_TOKEN_EOF))) {
                return true;
            }
        }
    do_umd:
        if (plan->factory_count != 0) {
            Budget *b = plan->budget;
            bool strict = plan->strict_mode;
            script_lazy_webpack_plan_destroy(plan);
            plan->budget = b;
            plan->strict_mode = strict;
        }
        *lexer = saved;
        if (parse_webpack5_iife_body(lexer, false, outer_parens, plan)) {
            return true;
        }
        if (plan->factory_count != 0) {
            Budget *b = plan->budget;
            bool strict = plan->strict_mode;
            script_lazy_webpack_plan_destroy(plan);
            plan->budget = b;
            plan->strict_mode = strict;
        }
        *lexer = saved;
        if (fn_paren
            && parse_webpack5_iife_body(lexer, true, outer_parens, plan)) {
            return true;
        }
        if (plan->factory_count != 0) {
            Budget *b = plan->budget;
            bool strict = plan->strict_mode;
            script_lazy_webpack_plan_destroy(plan);
            plan->budget = b;
            plan->strict_mode = strict;
        }
        *lexer = saved;
    }

    /* Try UMD wrapper: function(a, b) { <= 2 KiB } ( root , [(] function() { return <iife> } [)] ) */
    static const size_t max_umd_bytes = 2u * 1024u;
    size_t umd_start = lexer->offset;
    uint8_t umd_arity = 0;
    if (!expect_token(lexer, "(", NULL)
        || !parse_parameters(lexer, true, &umd_arity) || umd_arity != 2u
        || !expect_token(lexer, "{", NULL)
        || !skip_bounded_braces(lexer, umd_start + max_umd_bytes)) {
        return false;
    }
    size_t remaining_outer = outer_parens;
    if (remaining_outer > 0) {
        JsLexer saved = *lexer;
        JsToken maybe_rp;
        if (lexer_next(lexer, &maybe_rp) && token_is(source, &maybe_rp, ')')) {
            remaining_outer--;
        } else {
            *lexer = saved;
        }
    }
    if (!expect_token(lexer, "(", NULL)) return false;
    JsToken root_first, comma;
    if (!lexer_next(lexer, &root_first)
        || !skip_balanced_item(lexer, &root_first, ')', &comma)
        || !token_is(source, &comma, ',')) return false;
    JsToken factory_tok;
    if (!lexer_next(lexer, &factory_tok)) return false;
    bool factory_paren = false;
    if (token_is(source, &factory_tok, '(')) {
        factory_paren = true;
        if (!lexer_next(lexer, &factory_tok)) return false;
    }
    if (factory_tok.kind == JS_TOKEN_IDENTIFIER
        && bytes_equal(source, &factory_tok, "function")) {
        if (!expect_token(lexer, "(", NULL)
            || !expect_token(lexer, ")", NULL)
            || !expect_token(lexer, "{", NULL)) return false;
    } else if (token_is(source, &factory_tok, '(')) {
        if (!expect_token(lexer, ")", NULL)
            || !expect_token(lexer, "=>", NULL)
            || !expect_token(lexer, "{", NULL)) return false;
    } else {
        return false;
    }
    JsToken ret_tok;
    if (!lexer_next(lexer, &ret_tok)) return false;
    while (ret_tok.kind == JS_TOKEN_STRING) {
        if (bytes_equal(source, &ret_tok, "\"use strict\"")
            || bytes_equal(source, &ret_tok, "'use strict'")) {
            plan->strict_mode = true;
        }
        if (!expect_token(lexer, ";", NULL)
            || !lexer_next(lexer, &ret_tok)) return false;
    }
    if (ret_tok.kind != JS_TOKEN_IDENTIFIER
        || !bytes_equal(source, &ret_tok, "return")) return false;
    JsToken inner;
    if (!lexer_next(lexer, &inner)) return false;
    bool inner_paren = false;
    if (token_is(source, &inner, '(')) {
        inner_paren = true;
        if (!lexer_next(lexer, &inner)) return false;
    }
    if (inner.kind != JS_TOKEN_IDENTIFIER
        || !bytes_equal(source, &inner, "function")) return false;
    if (!parse_webpack_iife_body(lexer, inner_paren, plan)) return false;
    JsToken after_ret;
    if (!lexer_next(lexer, &after_ret)) return false;
    if (token_is(source, &after_ret, ';')) {
        if (!lexer_next(lexer, &after_ret)) return false;
    }
    if (!token_is(source, &after_ret, '}')) return false;
    if (factory_paren && !expect_token(lexer, ")", NULL)) return false;
    if (!expect_token(lexer, ")", NULL)) return false;
    for (size_t i = 0; i < remaining_outer; i++) {
        if (!expect_token(lexer, ")", NULL)) return false;
    }
    JsToken tail;
    if (!lexer_next(lexer, &tail)) return false;
    if (token_is(source, &tail, ';')) {
        if (!lexer_next(lexer, &tail)) return false;
    }
    return tail.kind == JS_TOKEN_EOF;
}

/* Skip a bounded leading IIFE prelude such as a bundler debug-id wrapper
   (`!function(){...}();` or `!function(){...}(),`) before the chunk push.
   Because its body is closed inside a function expression, it cannot bind
   any top-level lexical or var names that factories could observe. */
static bool skip_leading_iife_prelude(JsLexer *lexer, JsToken *token)
{
    if (!token_is(lexer->source, token, '!')) return false;
    JsToken next;
    if (!lexer_next(lexer, &next)
        || !bytes_equal(lexer->source, &next, "function")
        || !expect_token(lexer, "(", NULL)
        || !expect_token(lexer, ")", NULL)
        || !expect_token(lexer, "{", NULL)) return false;
    size_t braces = 1;
    while (braces != 0) {
        if (!lexer_next(lexer, &next) || next.kind == JS_TOKEN_EOF
            || next.end > SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT) return false;
        if (next.kind != JS_TOKEN_PUNCTUATOR) continue;
        if (token_is(lexer->source, &next, '{')) braces++;
        else if (token_is(lexer->source, &next, '}')) braces--;
    }
    if (!expect_token(lexer, "(", NULL)
        || !expect_token(lexer, ")", NULL)
        || !lexer_next(lexer, &next)) return false;
    if (!token_is(lexer->source, &next, ';')
        && !token_is(lexer->source, &next, ',')) return false;
    if (next.end > SCRIPT_LAZY_SIGNATURE_SCAN_LIMIT) return false;
    return lexer_next(lexer, token);
}

bool script_lazy_webpack_plan_create_ex(Budget *budget, const char *source,
                                        size_t source_length, bool module,
                                        ScriptLazyWebpackPlan *plan)
{
    if (plan != NULL) memset(plan, 0, sizeof(*plan));
    if (budget == NULL || source == NULL || source_length == 0
        || source_length > SCRIPT_LAZY_SCAN_BYTE_LIMIT || plan == NULL
        || !has_bounded_webpack_signature(source, source_length, module)
        || memchr(source, '\0', source_length) != NULL) {
        return false;
    }
    plan->budget = budget;
    if (module) plan->strict_mode = true;
    /* One token always consumes at least one previously unconsumed source
       byte.  Nested template-expression lexers share this counter, keeping
       adversarial nesting within a single linear token-work allowance. */
    size_t work_remaining = source_length + 64u;
    JsLexer lexer = {
        .source = source,
        .length = source_length,
        .offset = utf8_bom_length(source, source_length),
        .work_remaining = &work_remaining,
        .expression_expected = true
    };
    JsToken token;
    if (!lexer_next(&lexer, &token)) goto reject;
    while (token.kind == JS_TOKEN_STRING) {
        if (bytes_equal(source, &token, "\"use strict\"")
            || bytes_equal(source, &token, "'use strict'")) {
            plan->strict_mode = true;
        }
        if (!expect_token(&lexer, ";", NULL)
            || !lexer_next(&lexer, &token)) goto reject;
    }
    if (!module
        && (token_is(source, &token, '!') || token_is(source, &token, '('))) {
        JsLexer umd_saved = lexer;
        Budget *saved_budget = plan->budget;
        bool saved_strict = plan->strict_mode;
        if (parse_webpack_umd_or_iife(&lexer, &token, plan)) {
            return true;
        }
        script_lazy_webpack_plan_destroy(plan);
        plan->budget = saved_budget;
        plan->strict_mode = saved_strict;
        lexer = umd_saved;
    }
    if (token_is(source, &token, '!')) {
        if (!skip_leading_iife_prelude(&lexer, &token)) goto reject;
        /* A string literal after a non-directive statement is an ordinary
           expression statement in ECMAScript, never a Directive Prologue,
           so do not set plan->strict_mode here. */
        while (token.kind == JS_TOKEN_STRING) {
            if (!expect_token(&lexer, ";", NULL)
                || !lexer_next(&lexer, &token)) goto reject;
        }
    }
    if (module && token.kind == JS_TOKEN_IDENTIFIER
        && (bytes_equal(source, &token, "performance")
            || bytes_equal(source, &token, "export"))) {
        if (!parse_rspack_esm_module(&lexer, &token, plan)) goto reject;
        return true;
    }
    bool had_global_prelude = false;
    if (!module && !token_is(source, &token, '(')) {
        size_t before = token.begin;
        if (!skip_classic_global_prelude(&lexer, &token)) goto reject;
        had_global_prelude = token.begin != before;
    }
    if (!token_is(source, &token, '(')) goto reject;
    JsLexer after_lparen = lexer;
    JsToken first_root, access_op, first_name, op_after;
    if (!lexer_next(&lexer, &first_root)
        || !recognized_root(source, &first_root, module)
        || !lexer_next(&lexer, &access_op)) goto reject;
    bool bracketed = token_is(source, &access_op, '[');
    if (!bracketed && !token_is(source, &access_op, '.')) goto reject;
    if (!lexer_next(&lexer, &first_name)) goto reject;
    if (bracketed && !expect_token(&lexer, "]", NULL)) goto reject;
    if (!lexer_next(&lexer, &op_after)) goto reject;

    if (!had_global_prelude
        && (token_is(source, &op_after, '|')
            || bytes_equal(source, &op_after, "||"))) {
        /* Turbopack: (root.TURBOPACK||(root.TURBOPACK=[])).push([...]) */
        JsToken second_root, second_name;
        if (!bytes_equal(source, &op_after, "||")
            || !recognized_turbopack_prop(source, &first_name, bracketed)
            || !expect_token(&lexer, "(", NULL)
            || !lexer_next(&lexer, &second_root)
            || !tokens_equal(source, &first_root, &second_root)
            || !expect_token(&lexer, bracketed ? "[" : ".", NULL)
            || !lexer_next(&lexer, &second_name)
            || !tokens_equal(source, &first_name, &second_name)
            || (bracketed && !expect_token(&lexer, "]", NULL))
            || !expect_token(&lexer, "=", NULL)
            || !expect_token(&lexer, "[", NULL)
            || !expect_token(&lexer, "]", NULL)
            || !expect_token(&lexer, ")", NULL)
            || !expect_token(&lexer, ")", NULL)
            || !expect_token(&lexer, ".", NULL)
            || !expect_token(&lexer, "push", NULL)
            || !expect_token(&lexer, "(", NULL)
            || !expect_token(&lexer, "[", NULL)
            || !parse_turbopack_array(&lexer, module, plan)) goto reject;
        return true;
    }

    /* Webpack / Rspack / Loadable chunk registration (single or multi-push). */
    lexer = after_lparen;
    JsToken chunk_name = {0};
    bool more_follows = false;
    bool allow_any_name = !module;
    if (!parse_webpack_push_after_lparen(
            &lexer, module, NULL, allow_any_name, &chunk_name, plan,
            !module, &more_follows)) goto reject;
    /* A single-push custom chunk global name is only accepted when it was
       either a known bundler global or part of a multi-push bundle. */
    size_t push_count = 1;
    while (more_follows) {
        if (!lexer_next(&lexer, &token)) goto reject;
        while (token.kind == JS_TOKEN_STRING
               || (token.kind == JS_TOKEN_IDENTIFIER
                   && bytes_equal(source, &token, "var"))) {
            if (token.kind == JS_TOKEN_STRING) {
                if (!expect_token(&lexer, ";", NULL)
                    || !lexer_next(&lexer, &token)) goto reject;
            } else {
                JsToken var_name;
                if (!lexer_next(&lexer, &var_name)
                    || !tokens_equal(source, &var_name, &chunk_name)
                    || !expect_token(&lexer, ";", NULL)
                    || !lexer_next(&lexer, &token)) goto reject;
            }
        }
        if (token.kind == JS_TOKEN_EOF) {
            more_follows = false;
            break;
        }
        if (token_is(source, &token, '(')) {
            JsLexer saved = lexer;
            bool next_more = false;
            if (parse_webpack_push_after_lparen(
                    &lexer, false, &chunk_name, true, NULL, plan,
                    true, &next_more)) {
                push_count++;
                more_follows = next_more;
                continue;
            }
            lexer = saved;
        }
        /* Reached trailing epilogue after multi-push registrations. */
        if (push_count < 2
            || !validate_bounded_multi_push_tail(&lexer, &token)) goto reject;
        more_follows = false;
    }
    if (push_count == 1
        && (had_global_prelude || !recognized_chunk_name(source, &chunk_name))) {
        goto reject;
    }
    return true;

reject:
    script_lazy_webpack_plan_destroy(plan);
    return false;
}

bool script_lazy_webpack_plan_create(Budget *budget, const char *source,
                                     size_t source_length,
                                     ScriptLazyWebpackPlan *plan)
{
    return script_lazy_webpack_plan_create_ex(
        budget, source, source_length, false, plan);
}

static size_t wrapper_length(const ScriptLazyFactory *factory,
                             uint32_t bundle_id, size_t factory_index)
{
    static const char *const parameters[] = {"", "$a", "$a,$b", "$a,$b,$c"};
    int result;
    if (factory->kind == SCRIPT_LAZY_FACTORY_ARROW) {
        result = snprintf(NULL, 0, "__tilefinchLazyWebpackWrap(%u,%zu)",
                          (unsigned) bundle_id, factory_index);
    } else if (factory->kind == SCRIPT_LAZY_FACTORY_METHOD) {
        result = snprintf(NULL, 0, ":__tilefinchLazyWebpackWrap(%u,%zu)",
                          (unsigned) bundle_id, factory_index);
    } else {
        result = snprintf(
            NULL, 0,
            "__tilefinchLazyWebpackWrap(%u,%zu,function(%s){return "
            "__tilefinchLazyWebpackInvoke(%u,%zu,this,arguments)})",
            (unsigned) bundle_id, factory_index, parameters[factory->arity],
            (unsigned) bundle_id, factory_index);
    }
    return result < 0 ? SIZE_MAX : (size_t) result;
}

static bool render_wrapper(char *output, size_t capacity,
                           const ScriptLazyFactory *factory,
                           uint32_t bundle_id, size_t factory_index,
                           size_t *written)
{
    static const char *const parameters[] = {"", "$a", "$a,$b", "$a,$b,$c"};
    int result;
    if (factory->kind == SCRIPT_LAZY_FACTORY_ARROW) {
        result = snprintf(output, capacity,
                          "__tilefinchLazyWebpackWrap(%u,%zu)",
                          (unsigned) bundle_id, factory_index);
    } else if (factory->kind == SCRIPT_LAZY_FACTORY_METHOD) {
        result = snprintf(output, capacity,
                          ":__tilefinchLazyWebpackWrap(%u,%zu)",
                          (unsigned) bundle_id, factory_index);
    } else {
        result = snprintf(
            output, capacity,
            "__tilefinchLazyWebpackWrap(%u,%zu,function(%s){return "
            "__tilefinchLazyWebpackInvoke(%u,%zu,this,arguments)})",
            (unsigned) bundle_id, factory_index, parameters[factory->arity],
            (unsigned) bundle_id, factory_index);
    }
    if (result < 0 || (size_t) result >= capacity) return false;
    *written = (size_t) result;
    return true;
}

bool script_lazy_webpack_render(Budget *budget, const char *source,
                                size_t source_length,
                                const ScriptLazyWebpackPlan *plan,
                                uint32_t bundle_id, char **output,
                                size_t *output_length)
{
    if (output != NULL) *output = NULL;
    if (output_length != NULL) *output_length = 0;
    if (budget == NULL || source == NULL || plan == NULL
        || plan->factory_count == 0 || output == NULL
        || output_length == NULL) return false;
    size_t length = source_length;
    size_t previous_end = 0;
    for (size_t i = 0; i < plan->factory_count; i++) {
        const ScriptLazyFactory *factory = &plan->factories[i];
        if (factory->source_offset < previous_end
            || factory->source_offset > source_length
            || factory->source_length > source_length - factory->source_offset
            || factory->arity > 3) return false;
        size_t replacement = wrapper_length(factory, bundle_id, i);
        if (length < factory->source_length
            || replacement > SIZE_MAX - (length - factory->source_length)) {
            return false;
        }
        length = length - factory->source_length + replacement;
        previous_end = factory->source_offset + factory->source_length;
    }
    if (length == SIZE_MAX) return false;
    char *rendered = js_malloc(budget, length + 1);
    if (rendered == NULL) return false;
    size_t input_at = 0, output_at = 0;
    for (size_t i = 0; i < plan->factory_count; i++) {
        const ScriptLazyFactory *factory = &plan->factories[i];
        size_t prefix = factory->source_offset - input_at;
        memcpy(rendered + output_at, source + input_at, prefix);
        output_at += prefix;
        size_t added = 0;
        if (!render_wrapper(rendered + output_at, length + 1 - output_at,
                            factory, bundle_id, i, &added)) {
            budget_free(budget, rendered);
            return false;
        }
        output_at += added;
        input_at = factory->source_offset + factory->source_length;
    }
    memcpy(rendered + output_at, source + input_at, source_length - input_at);
    output_at += source_length - input_at;
    if (output_at != length) {
        budget_free(budget, rendered);
        return false;
    }
    rendered[length] = '\0';
    *output = rendered;
    *output_length = length;
    return true;
}

void script_lazy_webpack_plan_destroy(ScriptLazyWebpackPlan *plan)
{
    if (plan == NULL) return;
    budget_free(plan->budget, plan->factories);
    memset(plan, 0, sizeof(*plan));
}
