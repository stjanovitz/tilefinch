#ifndef TILEFINCH_URL_H
#define TILEFINCH_URL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What an address fits, terminator included: every URL buffer, the parser
   and every function below that writes an address keep this bound. */
#define TILEFINCH_URL_SERIALIZED_LIMIT 2048
/* What an intermediate hop of a navigation's redirect chain, or the address
   of a script's own request, may be. Sign-in hand-overs put one-time tokens
   of several kilobytes in a Location. Only the fetch hop machine and the
   record of a script's request hold such an address, in a budget-owned
   string built with the _long writers below; the rules a hop must pass read it
   with tilefinch_url_parse_long, and the checks that answer with an origin
   or a yes/no (origin, same-origin, site, downgrade, trustworthy) accept
   it. Everything else keeps TILEFINCH_URL_SERIALIZED_LIMIT: the document a
   chain ends on must fit it. */
#define TILEFINCH_URL_LONG_LIMIT 8192
#define TILEFINCH_ORIGIN_SERIALIZED_LIMIT 320

typedef enum {
    TILEFINCH_URL_SCHEME_INVALID = 0,
    TILEFINCH_URL_SCHEME_HTTP,
    TILEFINCH_URL_SCHEME_HTTPS
} TilefinchUrlScheme;

/* A non-owning view over an absolute HTTP(S) URL. Offsets refer to value and
   remain valid only while value remains alive. The effective port is always
   populated, including when the source omitted a port. */
typedef struct {
    const char *value;
    size_t length;
    TilefinchUrlScheme scheme;
    size_t scheme_length;
    size_t authority_offset;
    size_t authority_length;
    size_t host_offset;
    size_t host_length;
    size_t path_offset;
    size_t path_length;
    size_t query_offset;
    size_t query_length;
    size_t fragment_offset;
    size_t fragment_length;
    uint16_t port;
    bool explicit_port;
    bool ipv6_literal;
    bool has_query;
    bool has_fragment;
} TilefinchUrl;

bool tilefinch_url_parse(const char *value, TilefinchUrl *url);
/* The same view of an address up to TILEFINCH_URL_LONG_LIMIT - 1 bytes, for
   code a redirect hop's address passes through. A caller reads the view in
   place; one that copies it bounds the copy itself. */
bool tilefinch_url_parse_long(const char *value, TilefinchUrl *url);
bool tilefinch_url_is_secure(const TilefinchUrl *url);
/* Secure-context transport gate used for fingerprinting-sensitive browser
   metadata. HTTPS is trustworthy; HTTP is accepted only for localhost and
   loopback fixture/development origins. */
bool tilefinch_url_potentially_trustworthy(const char *value);
bool tilefinch_url_same_origin(const char *left, const char *right);
bool tilefinch_url_is_downgrade(const char *source, const char *target);
bool tilefinch_url_origin(const char *value, char *output, size_t output_size);
bool tilefinch_url_normalize(const char *value, char *output,
                          size_t output_size);
/* Canonical network/cache identity: normalized HTTP(S) URL without a
   fragment, since fragments are never part of an HTTP request target. */
bool tilefinch_url_request_key(const char *value, char *output,
                            size_t output_size);
/* A reference as markup writes it: surrounding space, characters that need
   encoding and names outside ASCII are taken as the URL Standard takes
   them. */
bool tilefinch_url_resolve(const char *base, const char *reference,
                        char *output, size_t output_size);
/* The same three writers for a redirect hop: an input or a result may be up
   to TILEFINCH_URL_LONG_LIMIT - 1 bytes. The plain normalizers refuse any
   input of TILEFINCH_URL_SERIALIZED_LIMIT bytes or more, and the plain
   resolver such a result, whatever the output buffer holds. */
bool tilefinch_url_normalize_long(const char *value, char *output,
                                  size_t output_size);
bool tilefinch_url_request_key_long(const char *value, char *output,
                                    size_t output_size);
bool tilefinch_url_resolve_long(const char *base, const char *reference,
                                char *output, size_t output_size);
/* Rewrites an absolute HTTP URL to HTTPS without a downgrade fallback.
   An explicit :80 is mapped to :443; other explicit ports are retained. */
bool tilefinch_url_upgrade_to_https(const char *value, char *output,
                                    size_t output_size);
bool tilefinch_url_upgrade_to_https_long(const char *value, char *output,
                                         size_t output_size);

/* Schemeful site identity: scheme plus the PSL-derived registrable domain.
   Ports do not split a site. IP literals, single-label hosts, and inputs with
   no registrable domain conservatively retain their canonical host. */
bool tilefinch_url_site_key(const char *value, char *output, size_t output_size);

/* Whether host[0..host_length) equals domain or is a subdomain of it (the
   match is preceded by '.'), comparing ASCII case-insensitively. Neither
   span is trimmed or normalized here. */
bool tilefinch_host_within(const char *host, size_t host_length,
                           const char *domain, size_t domain_length);

typedef enum {
    /* An ordinary name: the last label is not a number. */
    TILEFINCH_HOST_IPV4_NAME = 0,
    /* An IPv4 address in any form inet_aton, curl and the URL Standard's
       IPv4 parser accept: one to four decimal, 0x-hex or 0-octal parts, so
       134744072, 0x08080808, 8.526344 and 010.8.8.8 all denote 8.8.8.8. */
    TILEFINCH_HOST_IPV4_ADDRESS,
    /* The last label is a number but the host is no valid address (an
       out-of-range part, a stray digit, too many parts). The URL Standard
       rejects such a host; a resolver may still map it somewhere, so
       callers must not trust it as local. */
    TILEFINCH_HOST_IPV4_INVALID
} TilefinchHostIpv4;

/* Classifies host[0..host_length) by the URL Standard's "ends in a number"
   rule and, for an address, stores it in network order in address[4]. Every
   local/private decision made from a host string goes through this, so the
   policy sees the address the resolver will connect to. */
TilefinchHostIpv4 tilefinch_host_ipv4(const char *host, size_t host_length,
                                      unsigned char address[4]);

/* Referrer-Policy tokens. A policy code is 0 for the empty (default) policy
   and 1 + the token's position in the specification's list otherwise. Codes
   are stored (module-map entries, computed image styles), so the order is
   fixed; TILEFINCH_REFERRER_POLICY_COUNT is the highest code. */
#define TILEFINCH_REFERRER_POLICY_COUNT 8u
#define TILEFINCH_REFERRER_POLICY_UNKNOWN UINT8_MAX
/* Lowercase token for a code: "" for 0, NULL past the last code. */
const char *tilefinch_referrer_policy_name(uint8_t code);
/* Code of the exact token value[0..length) (0 for an empty span), or
   TILEFINCH_REFERRER_POLICY_UNKNOWN. fold_case compares ASCII
   case-insensitively; callers trim whitespace themselves. */
uint8_t tilefinch_referrer_policy_code(const char *value, size_t length,
                                       bool fold_case);
/* Canonical spelling, including the empty policy; NULL is not a token. */
bool tilefinch_referrer_policy_valid(const char *policy);

/* Value of one hexadecimal digit (either case), or -1. */
int tilefinch_hex_digit(unsigned char c);
/* Decodes %XX escapes of a NUL-terminated string in place. Refuses (with
   the string unspecified) a truncated or non-hex escape and an encoded
   NUL. */
bool tilefinch_url_percent_decode(char *text);

#endif
