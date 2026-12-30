#include "tilefinch/security_gate.h"

#include <strings.h>

bool tilefinch_security_gate_eval_allowed(
    const TilefinchContentSecurityPolicy *csp,
    TilefinchSecurityEvalKind kind,
    bool dynamic_code_allowed)
{
    if (kind == TILEFINCH_SECURITY_EVAL_WASM) {
        return csp == NULL || tilefinch_csp_allows_wasm_eval(csp);
    }
    if (kind == TILEFINCH_SECURITY_EVAL_WORKER_TIMER) {
        return dynamic_code_allowed
            && (csp == NULL || tilefinch_csp_allows_dynamic_code(csp));
    }
    return dynamic_code_allowed
        && (csp == NULL || tilefinch_csp_allows_dynamic_code(csp));
}

bool tilefinch_security_gate_corp_allows(
    const TilefinchSecurityCorpCheck *check)
{
    if (check == NULL) return false;
    TilefinchCrossOriginResourcePolicy corp = TILEFINCH_CORP_UNSPECIFIED;
    if (check->use_structured_corp) {
        if (check->structured_corp_invalid) return false;
        corp = check->structured_corp;
    } else {
        if (check->response_headers_truncated) return false;
        bool saw_corp = false;
        size_t offset = 0;
        const char *headers = check->response_headers;
        size_t headers_length = headers == NULL
            ? 0u : check->response_headers_length;
        while (offset < headers_length) {
            const char *line = headers + offset;
            const char *nl = memchr(line, '\n', headers_length - offset);
            size_t len = nl == NULL ? headers_length - offset
                                    : (size_t) (nl - line);
            const char *colon = memchr(line, ':', len);
            if (colon != NULL && (size_t) (colon - line) == 28u
                && strncasecmp(line, "cross-origin-resource-policy", 28u)
                       == 0) {
                if (saw_corp) return false;
                saw_corp = true;
                const char *v = colon + 1;
                const char *e = line + len;
                while (v < e && (*v == ' ' || *v == '\t')) v++;
                while (e > v && (e[-1] == ' ' || e[-1] == '\t'
                                 || e[-1] == '\r')) {
                    e--;
                }
                size_t vlen = (size_t) (e - v);
                if (vlen == 11u && strncasecmp(v, "same-origin", 11u) == 0) {
                    corp = TILEFINCH_CORP_SAME_ORIGIN;
                } else if (vlen == 9u
                           && strncasecmp(v, "same-site", 9u) == 0) {
                    corp = TILEFINCH_CORP_SAME_SITE;
                } else if (vlen == 12u
                           && strncasecmp(v, "cross-origin", 12u) == 0) {
                    corp = TILEFINCH_CORP_CROSS_ORIGIN;
                } else {
                    return false;
                }
            }
            offset += len + (nl == NULL ? 0u : 1u);
        }
    }
    if (corp == TILEFINCH_CORP_SAME_ORIGIN) return false;
    if (corp == TILEFINCH_CORP_SAME_SITE) {
        if (check->initiator_opaque || check->initiator_url == NULL
            || check->response_url == NULL) {
            return false;
        }
        TilefinchRequestContext corp_context = {
            .target_url = check->response_url,
            .initiator_url = check->initiator_url,
            .top_level_url = check->initiator_url,
            .method = "GET",
            .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = check->credentials,
            .destination = TILEFINCH_DESTINATION_FETCH,
            .initiator_opaque = check->initiator_opaque
        };
        return tilefinch_request_same_site(&corp_context);
    }
    return true;
}

bool tilefinch_security_gate_frame_ancestors_allowed(
    const TilefinchContentSecurityPolicy *response_csp,
    const char *child_url,
    const char *const *ancestor_urls,
    size_t ancestor_count,
    const char *response_headers,
    size_t response_headers_length)
{
    if (response_csp == NULL || child_url == NULL || child_url[0] == '\0'
        || ancestor_urls == NULL || ancestor_count == 0) {
        return false;
    }
    for (size_t i = 0; i < ancestor_count; i++) {
        if (ancestor_urls[i] == NULL || ancestor_urls[i][0] == '\0') {
            return false;
        }
        if (!tilefinch_frame_embedding_allowed(
                response_csp, child_url, ancestor_urls[i],
                response_headers, response_headers_length)) {
            return false;
        }
    }
    return true;
}

bool tilefinch_security_gate_is_secure_context_chain(
    const char *document_url,
    const char *const *ancestor_urls,
    size_t ancestor_count)
{
    if (document_url == NULL || document_url[0] == '\0'
        || !tilefinch_url_potentially_trustworthy(document_url)) {
        return false;
    }
    if (ancestor_count != 0 && ancestor_urls == NULL) return false;
    for (size_t i = 0; i < ancestor_count; i++) {
        if (ancestor_urls[i] == NULL || ancestor_urls[i][0] == '\0'
            || !tilefinch_url_potentially_trustworthy(ancestor_urls[i])) {
            return false;
        }
    }
    return true;
}

bool tilefinch_security_gate_is_secure_context(
    const char *document_url,
    const char *top_level_url)
{
    if (top_level_url == NULL || top_level_url[0] == '\0') {
        return tilefinch_security_gate_is_secure_context_chain(
            document_url, NULL, 0u);
    }
    return tilefinch_security_gate_is_secure_context_chain(
        document_url, &top_level_url, 1u);
}
