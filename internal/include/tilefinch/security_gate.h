#ifndef TILEFINCH_SECURITY_GATE_H
#define TILEFINCH_SECURITY_GATE_H

#include "tilefinch/content_security_policy.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

typedef enum {
    TILEFINCH_SECURITY_EVAL_SCRIPT = 0,
    TILEFINCH_SECURITY_EVAL_WORKER_TIMER = 1,
    TILEFINCH_SECURITY_EVAL_WASM = 2
} TilefinchSecurityEvalKind;

typedef struct {
    const char *initiator_url;
    const char *response_url;
    bool initiator_opaque;
    TilefinchCredentialsMode credentials;
    bool use_structured_corp;
    bool structured_corp_invalid;
    TilefinchCrossOriginResourcePolicy structured_corp;
    const char *response_headers;
    size_t response_headers_length;
    bool response_headers_truncated;
} TilefinchSecurityCorpCheck;

typedef enum {
    /* Leaf filename with no directory separators, traversal, or control bytes. */
    TILEFINCH_SAFE_PATH_LEAF = 0,
    /* Relative config path with no '..', backslashes, or control bytes. */
    TILEFINCH_SAFE_PATH_CONFIG = 1,
    /* Storage directory obeying host/PSP device-prefix and traversal rules. */
    TILEFINCH_SAFE_PATH_STORAGE_DIR = 2
} TilefinchSafePathMode;

/* Single CSP evaluation gate for dynamic code (eval/Function), Worker string
   timers (setTimeout/setInterval with string source), and WebAssembly
   compile/instantiate ('wasm-unsafe-eval' or 'unsafe-eval'). */
bool tilefinch_security_gate_eval_allowed(
    const TilefinchContentSecurityPolicy *csp,
    TilefinchSecurityEvalKind kind,
    bool dynamic_code_allowed);

/* Single Fetch §4.9 Cross-Origin-Resource-Policy (CORP) gate for cross-origin
   no-cors responses. Fails closed on truncated, duplicate, or malformed CORP
   headers. */
bool tilefinch_security_gate_corp_allows(
    const TilefinchSecurityCorpCheck *check);

/* Single framing gate for CSP3 frame-ancestors and X-Frame-Options across the
   full ancestor chain up to the top-level document. Fails closed when the
   ancestor chain is empty or any ancestor fails. */
bool tilefinch_security_gate_frame_ancestors_allowed(
    const TilefinchContentSecurityPolicy *response_csp,
    const char *child_url,
    const char *const *ancestor_urls,
    size_t ancestor_count,
    const char *response_headers,
    size_t response_headers_length);

/* Single W3C Secure Contexts §3.2 gate checking both the document URL and any
   non-empty top-level document URL (or full ancestor URL chain) for potential
   trustworthiness. */
bool tilefinch_security_gate_is_secure_context(
    const char *document_url,
    const char *top_level_url);

bool tilefinch_security_gate_is_secure_context_chain(
    const char *document_url,
    const char *const *ancestor_urls,
    size_t ancestor_count);

/* Header-only path safety validator shared across tilefinch_core and
   standalone PSP boot/storage targets. */
static inline bool tilefinch_security_gate_safe_path(
    const char *path, TilefinchSafePathMode mode)
{
    if (path == NULL) return false;
    if (path[0] == '\0') return mode != TILEFINCH_SAFE_PATH_STORAGE_DIR;
    for (const unsigned char *p = (const unsigned char *) path; *p != '\0'; p++) {
        if (*p < 0x20u || *p == 0x7fu || *p == '\\') return false;
        if (mode == TILEFINCH_SAFE_PATH_LEAF && (*p == '/' || *p == ':'))
            return false;
    }
    if (mode == TILEFINCH_SAFE_PATH_LEAF && strcmp(path, ".") == 0)
        return false;
    if (strstr(path, "..") != NULL) return false;
    if (mode == TILEFINCH_SAFE_PATH_CONFIG) {
        if (path[0] == '/') return false;
        const char *colon = strchr(path, ':');
        if (colon != NULL) {
            bool allowed_device =
                strncmp(path, "ms0:/", 5) == 0
                || strncmp(path, "ef0:/", 5) == 0
                || strncmp(path, "host0:/", 7) == 0;
            if (!allowed_device || strchr(colon + 1, ':') != NULL)
                return false;
        }
    } else if (mode == TILEFINCH_SAFE_PATH_STORAGE_DIR) {
#if !defined(__PSP__)
        const char *colon = strchr(path, ':');
        const char *slash = strchr(path, '/');
        if (colon != NULL && (slash == NULL || colon < slash)) return false;
#else
        const char *colon = strchr(path, ':');
        if ((strncmp(path, "ms0:/", 5) != 0
             && strncmp(path, "ef0:/", 5) != 0
             && strncmp(path, "host0:/", 7) != 0)
            || colon == NULL || strchr(colon + 1, ':') != NULL) {
            return false;
        }
#endif
    }
    return true;
}

#endif
