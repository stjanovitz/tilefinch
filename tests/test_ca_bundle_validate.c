/* Unit tests for opt-in custom root CA bundle validation. */
#include "tilefinch/ca_bundle_validate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    uint8_t bytes[1024];
    size_t len;
} DerBuf;

static void der_append(DerBuf *out, const void *data, size_t n)
{
    memcpy(out->bytes + out->len, data, n);
    out->len += n;
}

static void der_wrap(DerBuf *out, uint8_t tag, const uint8_t *content, size_t n)
{
    out->len = 0;
    out->bytes[out->len++] = tag;
    if (n < 128u) {
        out->bytes[out->len++] = (uint8_t) n;
    } else if (n < 256u) {
        out->bytes[out->len++] = 0x81u;
        out->bytes[out->len++] = (uint8_t) n;
    } else {
        out->bytes[out->len++] = 0x82u;
        out->bytes[out->len++] = (uint8_t) (n >> 8);
        out->bytes[out->len++] = (uint8_t) (n & 0xffu);
    }
    der_append(out, content, n);
}

/* Build a minimal syntactically valid DER X.509 certificate:
   mode 0 = v3 CA (cA=TRUE, critical=TRUE)
   mode 1 = v3 CA (cA=TRUE, critical=FALSE, pathLen=0)
   mode 2 = v3 leaf (BasicConstraints present, cA=FALSE)
   mode 3 = v3 leaf (BasicConstraints empty SEQUENCE -> default cA=FALSE)
   mode 4 = v3 leaf (no BasicConstraints extension)
   mode 5 = v1 cert (no version tag, no extensions)
   mode 6 = v3 CA with BasicConstraints twice
   mode 7 = v3 CA whose BasicConstraints value has a trailing byte
   mode 8 = v3 CA whose cA BOOLEAN is 0x01 (not DER TRUE)
   mode 9 = v3 CA whose critical BOOLEAN is two bytes long
   mode 10 = v3 CA whose extension OCTET STRING overruns the extension
   mode 11 = v3 CA with keyUsage before BasicConstraints
   mode 12 = mode 0 with a two-byte serial (other base64 padding) */
static void build_synthetic_cert(DerBuf *cert, int mode)
{
    DerBuf tbs = {0};
    if (mode != 5) {
        /* [0] EXPLICIT INTEGER 2 (v3) */
        static const uint8_t v3[] = {0xa0u, 0x03u, 0x02u, 0x01u, 0x02u};
        der_append(&tbs, v3, sizeof(v3));
    }
    /* serialNumber: INTEGER 1 (mode 12: INTEGER 0x0101) */
    static const uint8_t serial[] = {0x02u, 0x01u, 0x01u};
    static const uint8_t serial2[] = {0x02u, 0x02u, 0x01u, 0x01u};
    if (mode == 12)
        der_append(&tbs, serial2, sizeof(serial2));
    else
        der_append(&tbs, serial, sizeof(serial));
    /* signature: SEQUENCE { OID sha256WithRSAEncryption, NULL } */
    static const uint8_t alg[] = {
        0x30u, 0x0du, 0x06u, 0x09u, 0x2au, 0x86u, 0x48u, 0x86u,
        0xf7u, 0x0du, 0x01u, 0x01u, 0x0bu, 0x05u, 0x00u
    };
    der_append(&tbs, alg, sizeof(alg));
    /* issuer: empty SEQUENCE */
    static const uint8_t empty_seq[] = {0x30u, 0x00u};
    der_append(&tbs, empty_seq, sizeof(empty_seq));
    /* validity: SEQUENCE { UTCTime, UTCTime } */
    static const uint8_t validity[] = {
        0x30u, 0x1eu,
        0x17u, 0x0du, '2', '5', '0', '1', '0', '1', '0', '0', '0', '0', '0', '0', 'Z',
        0x17u, 0x0du, '3', '5', '0', '1', '0', '1', '0', '0', '0', '0', '0', '0', 'Z'
    };
    der_append(&tbs, validity, sizeof(validity));
    /* subject: empty SEQUENCE */
    der_append(&tbs, empty_seq, sizeof(empty_seq));
    /* subjectPublicKeyInfo: SEQUENCE { alg, BIT STRING } */
    static const uint8_t spki[] = {
        0x30u, 0x14u,
        0x30u, 0x0du, 0x06u, 0x09u, 0x2au, 0x86u, 0x48u, 0x86u,
        0xf7u, 0x0du, 0x01u, 0x01u, 0x01u, 0x05u, 0x00u,
        0x03u, 0x03u, 0x00u, 0x01u, 0x02u
    };
    der_append(&tbs, spki, sizeof(spki));

    if (mode != 5) {
        DerBuf exts_body = {0};
        /* Extension: BasicConstraints critical=TRUE, SEQUENCE { BOOLEAN TRUE } */
        static const uint8_t bc_ca[] = {
            0x30u, 0x0fu,
            0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
            0x01u, 0x01u, 0xffu,
            0x04u, 0x05u, 0x30u, 0x03u, 0x01u, 0x01u, 0xffu
        };
        if (mode == 6) {
            der_append(&exts_body, bc_ca, sizeof(bc_ca));
            der_append(&exts_body, bc_ca, sizeof(bc_ca));
        } else if (mode == 7) {
            static const uint8_t ext[] = {
                0x30u, 0x10u,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x01u, 0x01u, 0xffu,
                0x04u, 0x06u, 0x30u, 0x03u, 0x01u, 0x01u, 0xffu, 0x00u
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 8) {
            static const uint8_t ext[] = {
                0x30u, 0x0fu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x01u, 0x01u, 0xffu,
                0x04u, 0x05u, 0x30u, 0x03u, 0x01u, 0x01u, 0x01u
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 9) {
            static const uint8_t ext[] = {
                0x30u, 0x10u,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x01u, 0x02u, 0xffu, 0xffu,
                0x04u, 0x05u, 0x30u, 0x03u, 0x01u, 0x01u, 0xffu
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 10) {
            static const uint8_t ext[] = {
                0x30u, 0x0fu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x01u, 0x01u, 0xffu,
                0x04u, 0x7fu, 0x30u, 0x03u, 0x01u, 0x01u, 0xffu
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 11) {
            static const uint8_t ku[] = {
                0x30u, 0x0bu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x0fu,
                0x04u, 0x04u, 0x03u, 0x02u, 0x01u, 0x06u
            };
            der_append(&exts_body, ku, sizeof(ku));
            der_append(&exts_body, bc_ca, sizeof(bc_ca));
        } else if (mode == 0 || mode == 12) {
            der_append(&exts_body, bc_ca, sizeof(bc_ca));
        } else if (mode == 1) {
            /* Extension: BasicConstraints non-critical, SEQUENCE { BOOLEAN TRUE, INTEGER 0 } */
            static const uint8_t ext[] = {
                0x30u, 0x0fu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x04u, 0x08u, 0x30u, 0x06u, 0x01u, 0x01u, 0xffu, 0x02u, 0x01u, 0x00u
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 2) {
            /* BasicConstraints cA=FALSE */
            static const uint8_t ext[] = {
                0x30u, 0x0cu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x04u, 0x05u, 0x30u, 0x03u, 0x01u, 0x01u, 0x00u
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 3) {
            /* BasicConstraints empty SEQUENCE (defaults to cA=FALSE) */
            static const uint8_t ext[] = {
                0x30u, 0x09u,
                0x06u, 0x03u, 0x55u, 0x1du, 0x13u,
                0x04u, 0x02u, 0x30u, 0x00u
            };
            der_append(&exts_body, ext, sizeof(ext));
        } else if (mode == 4) {
            /* Unrelated extension OID 2.5.29.15 (keyUsage) */
            static const uint8_t ext[] = {
                0x30u, 0x0bu,
                0x06u, 0x03u, 0x55u, 0x1du, 0x0fu,
                0x04u, 0x04u, 0x03u, 0x02u, 0x05u, 0xa0u
            };
            der_append(&exts_body, ext, sizeof(ext));
        }
        DerBuf exts_seq, exts_tag;
        der_wrap(&exts_seq, 0x30u, exts_body.bytes, exts_body.len);
        der_wrap(&exts_tag, 0xa3u, exts_seq.bytes, exts_seq.len);
        der_append(&tbs, exts_tag.bytes, exts_tag.len);
    }

    DerBuf tbs_seq;
    der_wrap(&tbs_seq, 0x30u, tbs.bytes, tbs.len);

    DerBuf cert_body = {0};
    der_append(&cert_body, tbs_seq.bytes, tbs_seq.len);
    der_append(&cert_body, alg, sizeof(alg));
    static const uint8_t sig[] = {0x03u, 0x04u, 0x00u, 0xdeu, 0xadu, 0xbeu};
    der_append(&cert_body, sig, sizeof(sig));
    der_wrap(cert, 0x30u, cert_body.bytes, cert_body.len);
}

static size_t encode_pem_cert(
    const DerBuf *der, char *out, size_t out_cap)
{
    static const char b64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t pos = 0;
    pos += (size_t) snprintf(out + pos, out_cap - pos,
                             "-----BEGIN CERTIFICATE-----\n");
    size_t col = 0;
    for (size_t i = 0; i < der->len; i += 3u) {
        uint32_t v = ((uint32_t) der->bytes[i]) << 16;
        size_t rem = der->len - i;
        if (rem > 1u) v |= ((uint32_t) der->bytes[i + 1u]) << 8;
        if (rem > 2u) v |= (uint32_t) der->bytes[i + 2u];
        char q[4] = {
            b64[(v >> 18) & 63u],
            b64[(v >> 12) & 63u],
            rem > 1u ? b64[(v >> 6) & 63u] : '=',
            rem > 2u ? b64[v & 63u] : '='
        };
        for (size_t j = 0; j < 4u; j++) {
            out[pos++] = q[j];
            if (++col == 64u) {
                out[pos++] = '\n';
                col = 0;
            }
        }
    }
    if (col != 0u) out[pos++] = '\n';
    pos += (size_t) snprintf(out + pos, out_cap - pos,
                             "-----END CERTIFICATE-----\n");
    return pos;
}

static TilefinchCaBundleError validate_text(const char *text)
{
    TilefinchCaBundleSummary summary = {0};
    summary.error = TILEFINCH_CA_BUNDLE_OK;
    bool ok = tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) text, strlen(text), &summary);
    if (ok != (summary.error == TILEFINCH_CA_BUNDLE_OK))
        return TILEFINCH_CA_BUNDLE_IO_ERROR;
    return summary.error;
}

static TilefinchCaBundleError validate_der(const uint8_t *der, size_t len)
{
    DerBuf buf = {0};
    der_append(&buf, der, len);
    char pem[4096];
    size_t pem_len = encode_pem_cert(&buf, pem, sizeof(pem));
    pem[pem_len] = '\0';
    return validate_text(pem);
}

static TilefinchCaBundleError validate_mode(int mode)
{
    DerBuf der;
    build_synthetic_cert(&der, mode);
    return validate_der(der.bytes, der.len);
}

/* Replaces every occurrence of `from` at the start of a line. */
static void prefix_lines(char *out, size_t cap, const char *in,
                         const char *from, const char *to)
{
    size_t from_len = strlen(from), to_len = strlen(to), o = 0;
    bool line_start = true;
    for (const char *p = in; *p != '\0' && o + to_len + 1u < cap;) {
        if (line_start && strncmp(p, from, from_len) == 0) {
            memcpy(out + o, to, to_len);
            o += to_len;
            p += from_len;
            line_start = false;
            continue;
        }
        line_start = *p == '\n';
        out[o++] = *p++;
    }
    out[o] = '\0';
}

/* Finding: the validator recognised a block only on a whole-line header,
   while Mbed TLS finds the header and footer anywhere. A leaf whose marker
   lines carry any prefix was skipped by the validator and trusted by the
   transport. */
static int test_boundary_markers_agree_with_mbedtls(const char *ca_pem)
{
    DerBuf leaf;
    build_synthetic_cert(&leaf, 2);
    char leaf_pem[2048], hidden[2048], text[8192];
    encode_pem_cert(&leaf, leaf_pem, sizeof(leaf_pem));
    static const char *const prefixes[] = {" ", "\t", "# ", "x"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        char with_prefix[16];
        snprintf(with_prefix, sizeof(with_prefix), "%s-----", prefixes[i]);
        prefix_lines(hidden, sizeof(hidden), leaf_pem, "-----", with_prefix);
        snprintf(text, sizeof(text), "%s%s", ca_pem, hidden);
        CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);
    }
    /* A marker anywhere in a comment line is refused; plain comments are
       ordinary in CA bundles and stay accepted. */
    snprintf(text, sizeof(text),
             "# see -----BEGIN CERTIFICATE----- below\n%s", ca_pem);
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);
    snprintf(text, sizeof(text), "%s# trailer -----END RSA KEY-----\n",
             ca_pem);
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);
    snprintf(text, sizeof(text),
             "Subject: Example Root\n\n%s\nissued by -- someone\n", ca_pem);
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_OK);
    /* Mbed TLS accepts a space after the header; the validator does not. */
    prefix_lines(text, sizeof(text), ca_pem,
                 "-----BEGIN CERTIFICATE-----",
                 "-----BEGIN CERTIFICATE----- ");
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);
    /* Only one carriage return belongs to a line end. */
    prefix_lines(text, sizeof(text), ca_pem,
                 "-----BEGIN CERTIFICATE-----",
                 "-----BEGIN CERTIFICATE-----\r\r");
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);
    return 0;
}

/* Body lines: Mbed TLS's base64 skips trailing spaces and rejects tabs and
   lone carriage returns; the validator rejects all of them, so it is never
   the laxer reader. Encrypted-PEM headers are not base64 either. */
static int test_body_lines_strict(const char *ca_pem)
{
    char text[4096];
    const char *body = strchr(ca_pem, '\n') + 1;
    size_t header_len = (size_t) (body - ca_pem);
    static const char *const inserts[] = {
        " ", "\t", "\r", "Proc-Type: 4,ENCRYPTED\n", "DEK-Info: AES-128-CBC,00\n"
    };
    for (size_t i = 0; i < sizeof(inserts) / sizeof(inserts[0]); i++) {
        snprintf(text, sizeof(text), "%.*s%s%s", (int) header_len, ca_pem,
                 inserts[i], body);
        CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_INVALID_PEM);
    }
    /* Trailing space on a body line. */
    const char *eol = strchr(body, '\n');
    snprintf(text, sizeof(text), "%.*s %s", (int) (eol - ca_pem), ca_pem, eol);
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_INVALID_PEM);
    /* CRLF throughout, and a final footer without a newline, are fine. */
    char crlf[4096];
    size_t o = 0;
    for (const char *p = ca_pem; *p != '\0'; p++) {
        if (*p == '\n') crlf[o++] = '\r';
        crlf[o++] = *p;
    }
    crlf[o] = '\0';
    CHECK(validate_text(crlf) == TILEFINCH_CA_BUNDLE_OK);
    snprintf(text, sizeof(text), "%.*s", (int) (strlen(ca_pem) - 1u), ca_pem);
    CHECK(validate_text(text) == TILEFINCH_CA_BUNDLE_OK);
    /* The caller provides the terminator the C-string reader relies on. */
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) ca_pem, strlen(ca_pem) - 1u, NULL));
    return 0;
}

static int test_base64_padding(void)
{
    /* Both padded lengths decode (the synthetic certificates differ by one
       serial byte). */
    DerBuf a, b;
    build_synthetic_cert(&a, 0);
    build_synthetic_cert(&b, 12);
    CHECK(a.len % 3u != b.len % 3u);
    CHECK(validate_mode(0) == TILEFINCH_CA_BUNDLE_OK);
    CHECK(validate_mode(12) == TILEFINCH_CA_BUNDLE_OK);
    static const char *const bad[] = {
        "QQ=A",       /* padding before a digit */
        "QQ===",      /* three pads */
        "Q===",       /* one digit then pads */
        "QR==",       /* nonzero bits under two pads */
        "QUJ=",       /* nonzero bits under one pad (J = 9) */
        "QUJD\nQ",    /* a lone digit after a full group */
        "=AAA",       /* leading pad */
        "QQ==QUJD",   /* data after padding */
        "QQ\n=\n=",   /* split padding is still a group */
    };
    char text[256];
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        snprintf(text, sizeof(text),
                 "-----BEGIN CERTIFICATE-----\n%s\n-----END CERTIFICATE-----\n",
                 bad[i]);
        TilefinchCaBundleError err = validate_text(text);
        /* Split padding is legal base64 but not a certificate. */
        CHECK(err == (i == 8u ? TILEFINCH_CA_BUNDLE_INVALID_CERT
                              : TILEFINCH_CA_BUNDLE_INVALID_PEM));
    }
    /* An empty body is not a certificate. */
    CHECK(validate_text("-----BEGIN CERTIFICATE-----\n"
                        "-----END CERTIFICATE-----\n")
          == TILEFINCH_CA_BUNDLE_INVALID_PEM);
    return 0;
}

static int test_der_lengths(void)
{
    /* Indefinite length, five length octets, non-minimal long forms, a
       length that runs past the input, a length that would wrap a 32-bit
       size, high tag numbers, and trailing bytes after the certificate. */
    static const uint8_t indefinite[] = {0x30u, 0x80u, 0x00u, 0x00u};
    static const uint8_t five[] = {0x30u, 0x85u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u};
    static const uint8_t short_as_long[] = {0x30u, 0x81u, 0x02u, 0x05u, 0x00u};
    static const uint8_t leading_zero[] = {0x30u, 0x82u, 0x00u, 0x02u, 0x05u, 0x00u};
    static const uint8_t past_end[] = {0x30u, 0x82u, 0x01u, 0x00u, 0x05u, 0x00u};
    static const uint8_t wrap[] = {0x30u, 0x84u, 0xffu, 0xffu, 0xffu, 0xfeu, 0x05u, 0x00u};
    static const uint8_t truncated_len[] = {0x30u, 0x83u, 0x01u};
    static const uint8_t high_tag[] = {0x3fu, 0x01u, 0x00u};
    static const uint8_t lone_tag[] = {0x30u};
    const struct { const uint8_t *der; size_t len; } cases[] = {
        {indefinite, sizeof(indefinite)}, {five, sizeof(five)},
        {short_as_long, sizeof(short_as_long)},
        {leading_zero, sizeof(leading_zero)}, {past_end, sizeof(past_end)},
        {wrap, sizeof(wrap)}, {truncated_len, sizeof(truncated_len)},
        {high_tag, sizeof(high_tag)}, {lone_tag, sizeof(lone_tag)},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK(validate_der(cases[i].der, cases[i].len)
              == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    DerBuf ca;
    build_synthetic_cert(&ca, 0);
    CHECK(validate_der(ca.bytes, ca.len - 1u) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    ca.bytes[ca.len++] = 0x00u;
    CHECK(validate_der(ca.bytes, ca.len) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    /* Every prefix of a valid certificate is refused without reading past
       it (the sanitizer build checks the bounds). */
    build_synthetic_cert(&ca, 11);
    for (size_t len = 1; len < ca.len; len++)
        CHECK(validate_der(ca.bytes, len) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    return 0;
}

static int test_extension_structure(void)
{
    CHECK(validate_mode(6) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    CHECK(validate_mode(7) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    CHECK(validate_mode(8) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    CHECK(validate_mode(9) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    CHECK(validate_mode(10) == TILEFINCH_CA_BUNDLE_INVALID_CERT);
    CHECK(validate_mode(11) == TILEFINCH_CA_BUNDLE_OK);
    return 0;
}

int main(void)
{
    TilefinchCaBundleSummary summary = {0};

    /* 1. The shipped bundled root store must pass validation cleanly. */
    char bundled_path[1024];
    snprintf(bundled_path, sizeof(bundled_path),
             "%s/certs/roots.pem", TILEFINCH_TEST_SOURCE_DIR);
    CHECK(tilefinch_ca_bundle_validate_file(
        bundled_path, TILEFINCH_CA_BUNDLE_MAX_BYTES, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_OK);
    CHECK(summary.cert_count == 26u);
    CHECK(summary.bytes > 20000u && summary.bytes <= TILEFINCH_CA_BUNDLE_MAX_BYTES);

    /* 2. Synthetic CA certs (critical and non-critical BasicConstraints) pass. */
    DerBuf ca0, ca1, leaf_false, leaf_empty, leaf_noext, cert_v1;
    build_synthetic_cert(&ca0, 0);
    build_synthetic_cert(&ca1, 1);
    build_synthetic_cert(&leaf_false, 2);
    build_synthetic_cert(&leaf_empty, 3);
    build_synthetic_cert(&leaf_noext, 4);
    build_synthetic_cert(&cert_v1, 5);

    char pem0[2048], pem1[2048], pem_combo[4096];
    size_t len0 = encode_pem_cert(&ca0, pem0, sizeof(pem0));
    size_t len1 = encode_pem_cert(&ca1, pem1, sizeof(pem1));
    CHECK(tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem0, len0, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_OK && summary.cert_count == 1u);

    int combo_len = snprintf(pem_combo, sizeof(pem_combo),
                             "# Custom root 1\n%s\n# Custom root 2\n%s",
                             pem0, pem1);
    CHECK(combo_len > 0);
    CHECK(tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_combo, (size_t) combo_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_OK && summary.cert_count == 2u);

    /* 3. Non-CA / leaf / v1 certificates must be rejected. */
    char pem_leaf[2048];
    size_t leaf_len = encode_pem_cert(&leaf_false, pem_leaf, sizeof(pem_leaf));
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_leaf, leaf_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_NOT_CA);

    leaf_len = encode_pem_cert(&leaf_empty, pem_leaf, sizeof(pem_leaf));
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_leaf, leaf_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_NOT_CA);

    leaf_len = encode_pem_cert(&leaf_noext, pem_leaf, sizeof(pem_leaf));
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_leaf, leaf_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_NOT_CA);

    leaf_len = encode_pem_cert(&cert_v1, pem_leaf, sizeof(pem_leaf));
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_leaf, leaf_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_NOT_CA);

    /* 4. Private keys and other forbidden PEM blocks are rejected. */
    static const char priv_only[] =
        "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n";
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) priv_only, sizeof(priv_only) - 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);

    int mixed_len = snprintf(pem_combo, sizeof(pem_combo), "%s\n%s",
                             pem0, priv_only);
    CHECK(mixed_len > 0);
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) pem_combo, (size_t) mixed_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK);

    /* 5. Malformed PEM, embedded NUL, truncated DER, and empty input fail. */
    CHECK(!tilefinch_ca_bundle_validate_bytes(NULL, 0, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_EMPTY);

    static const char comments_only[] = "# Just comments\n\n";
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) comments_only, sizeof(comments_only) - 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_EMPTY);

    uint8_t nul_buf[512] = {0};
    memcpy(nul_buf, pem0, len0);
    nul_buf[len0] = '\0';
    CHECK(!tilefinch_ca_bundle_validate_bytes(nul_buf, len0 + 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_INVALID_PEM);

    static const char unclosed[] = "-----BEGIN CERTIFICATE-----\nAAAA\n";
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) unclosed, sizeof(unclosed) - 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_INVALID_PEM);

    static const char bad_b64[] =
        "-----BEGIN CERTIFICATE-----\n@@@@\n-----END CERTIFICATE-----\n";
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) bad_b64, sizeof(bad_b64) - 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_INVALID_PEM);

    static const char bad_der[] =
        "-----BEGIN CERTIFICATE-----\nAQIDBA==\n-----END CERTIFICATE-----\n";
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) bad_der, sizeof(bad_der) - 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_INVALID_CERT);

    /* 6. Size ceiling (> 64 KiB) and cert count ceiling (> 64) are enforced. */
    uint8_t *oversize = calloc(1, TILEFINCH_CA_BUNDLE_MAX_BYTES + 1u);
    CHECK(oversize != NULL);
    memset(oversize, '#', TILEFINCH_CA_BUNDLE_MAX_BYTES + 1u);
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        oversize, TILEFINCH_CA_BUNDLE_MAX_BYTES + 1u, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_TOO_LARGE);
    free(oversize);

    size_t many_cap = (TILEFINCH_CA_BUNDLE_MAX_CERTS + 2u) * (len0 + 2u);
    char *many = calloc(1, many_cap);
    CHECK(many != NULL);
    size_t many_len = 0;
    for (size_t i = 0; i <= TILEFINCH_CA_BUNDLE_MAX_CERTS; i++) {
        memcpy(many + many_len, pem0, len0);
        many_len += len0;
    }
    CHECK(many_len <= TILEFINCH_CA_BUNDLE_MAX_BYTES);
    CHECK(!tilefinch_ca_bundle_validate_bytes(
        (const uint8_t *) many, many_len, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_TOO_MANY_CERTS);
    free(many);

    /* 7. File validation: missing file, valid temp file, oversized temp file. */
    CHECK(!tilefinch_ca_bundle_validate_file(
        "/nonexistent/tilefinch-custom-roots-missing.pem",
        TILEFINCH_CA_BUNDLE_MAX_BYTES, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_MISSING);

    char tmp_path[128];
    snprintf(tmp_path, sizeof(tmp_path), "/tmp/tf-ca-test-%ld.pem",
             (long) getpid());
    FILE *f = fopen(tmp_path, "wb");
    CHECK(f != NULL);
    CHECK(fwrite(pem0, 1u, len0, f) == len0);
    fclose(f);
    CHECK(tilefinch_ca_bundle_validate_file(
        tmp_path, TILEFINCH_CA_BUNDLE_MAX_BYTES, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_OK && summary.cert_count == 1u);

    f = fopen(tmp_path, "wb");
    CHECK(f != NULL);
    for (size_t i = 0; i < TILEFINCH_CA_BUNDLE_MAX_BYTES + 16u; i++)
        fputc('#', f);
    fclose(f);
    CHECK(!tilefinch_ca_bundle_validate_file(
        tmp_path, TILEFINCH_CA_BUNDLE_MAX_BYTES, &summary));
    CHECK(summary.error == TILEFINCH_CA_BUNDLE_TOO_LARGE);
    (void) remove(tmp_path);

    CHECK(test_boundary_markers_agree_with_mbedtls(pem0) == 0);
    CHECK(test_body_lines_strict(pem0) == 0);
    CHECK(test_base64_padding() == 0);
    CHECK(test_der_lengths() == 0);
    CHECK(test_extension_structure() == 0);

    printf("ca_bundle_validate: all checks passed (bundled=%zu certs)\n",
           (size_t) 26u);
    return 0;
}
