#include "tilefinch/ca_bundle_validate.h"
#include "tilefinch/sha256.h"

#include <stdlib.h>
#include <string.h>

#if defined(__PSP__)
#include <pspiofilemgr.h>
#else
#include <errno.h>
#include <stdio.h>
#endif

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include <mbedtls/pem.h>
#include <mbedtls/x509_crt.h>
#endif

#define CA_DER_MAX_BYTES (16u * 1024u)

static const char ca_begin_cert[] = "-----BEGIN CERTIFICATE-----";
static const char ca_end_cert[] = "-----END CERTIFICATE-----";
/* Any line holding either prefix is a PEM boundary to some reader. */
static const char ca_begin_prefix[] = "-----BEGIN ";
static const char ca_end_prefix[] = "-----END ";

/* OID 2.5.29.19 (id-ce-basicConstraints): 06 03 55 1d 13 */
static const uint8_t ca_oid_basic_constraints[3] = {0x55u, 0x1du, 0x13u};

static bool ca_fail(
    TilefinchCaBundleSummary *summary, size_t bytes, size_t certs,
    TilefinchCaBundleError error)
{
    if (summary != NULL) {
        summary->bytes = bytes;
        summary->cert_count = certs;
        summary->error = error;
    }
    return false;
}

static int ca_b64_value(uint8_t c)
{
    if (c >= 'A' && c <= 'Z') return (int) (c - 'A');
    if (c >= 'a' && c <= 'z') return (int) (c - 'a') + 26;
    if (c >= '0' && c <= '9') return (int) (c - '0') + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Decodes a block body whose lines were already checked to hold only the
   base64 alphabet and '=' (see ca_body_line_ok); only line ends remain. */
static bool ca_decode_base64(
    const uint8_t *in, size_t in_len,
    uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint32_t acc = 0;
    unsigned quad = 0;
    unsigned pad = 0;
    size_t written = 0;
    for (size_t i = 0; i < in_len; i++) {
        uint8_t c = in[i];
        if (c == '\r' || c == '\n') continue;
        if (c == '=') {
            if (quad < 2u || pad >= 2u) return false;
            pad++;
            quad++;
            if (quad == 4u) {
                if (pad == 1u) {
                    if ((acc & 0x3u) != 0u) return false;
                    if (written + 2u > out_cap) return false;
                    out[written++] = (uint8_t) ((acc >> 10) & 0xffu);
                    out[written++] = (uint8_t) ((acc >> 2) & 0xffu);
                } else {
                    if ((acc & 0xfu) != 0u) return false;
                    if (written + 1u > out_cap) return false;
                    out[written++] = (uint8_t) ((acc >> 4) & 0xffu);
                }
                acc = 0;
                quad = 0;
            }
            continue;
        }
        if (pad != 0u) return false;
        int v = ca_b64_value(c);
        if (v < 0) return false;
        acc = (acc << 6) | (uint32_t) v;
        quad++;
        if (quad == 4u) {
            if (written + 3u > out_cap) return false;
            out[written++] = (uint8_t) ((acc >> 16) & 0xffu);
            out[written++] = (uint8_t) ((acc >> 8) & 0xffu);
            out[written++] = (uint8_t) (acc & 0xffu);
            acc = 0;
            quad = 0;
        }
    }
    if (quad != 0u || written == 0u) return false;
    *out_len = written;
    return true;
}

typedef struct {
    uint8_t tag;
    const uint8_t *value;
    size_t value_len;
    size_t total_len;
} DerTlv;

static bool ca_der_read(
    const uint8_t *buf, size_t len, size_t offset, DerTlv *out)
{
    if (offset > len || len - offset < 2u) return false;
    uint8_t tag = buf[offset];
    /* Reject high-tag-number form (unused in standard X.509). */
    if ((tag & 0x1fu) == 0x1fu) return false;
    uint8_t len_byte = buf[offset + 1u];
    size_t pos = offset + 2u;
    size_t vlen = 0;
    if ((len_byte & 0x80u) == 0u) {
        vlen = len_byte;
    } else {
        unsigned octets = len_byte & 0x7fu;
        /* Reject indefinite length and non-minimal / >4-byte lengths. */
        if (octets == 0u || octets > 4u || octets > len - pos) return false;
        if (buf[pos] == 0u) return false;
        for (unsigned i = 0; i < octets; i++)
            vlen = (vlen << 8) | buf[pos++];
        if (vlen < 128u) return false;
    }
    if (vlen > len - pos) return false;
    out->tag = tag;
    out->value = buf + pos;
    out->value_len = vlen;
    out->total_len = (pos - offset) + vlen;
    return true;
}

static bool ca_check_basic_constraints(
    const uint8_t *ext_value, size_t ext_len, bool *is_ca)
{
    /* BasicConstraints ::= SEQUENCE { cA BOOLEAN DEFAULT FALSE, ... } */
    DerTlv bc;
    if (!ca_der_read(ext_value, ext_len, 0, &bc)
        || bc.tag != 0x30u || bc.total_len != ext_len) {
        return false;
    }
    *is_ca = false;
    if (bc.value_len == 0u) return true;
    DerTlv first;
    if (!ca_der_read(bc.value, bc.value_len, 0, &first)) return false;
    if (first.tag == 0x01u) {
        if (first.value_len != 1u) return false;
        /* DER BOOLEAN: 0x00 = FALSE, 0xff = TRUE */
        if (first.value[0] == 0xffu)
            *is_ca = true;
        else if (first.value[0] != 0x00u)
            return false;
    }
    return true;
}

/* Validate top-level X.509 Certificate DER structure and BasicConstraints cA=TRUE. */
static TilefinchCaBundleError ca_validate_x509_der(
    const uint8_t *der, size_t len)
{
    DerTlv cert;
    if (!ca_der_read(der, len, 0, &cert)
        || cert.tag != 0x30u || cert.total_len != len) {
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    /* Certificate ::= SEQUENCE { tbsCertificate, signatureAlgorithm, signatureValue } */
    DerTlv tbs, sig_alg, sig_val;
    size_t pos = 0;
    if (!ca_der_read(cert.value, cert.value_len, pos, &tbs)
        || tbs.tag != 0x30u) {
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    pos += tbs.total_len;
    if (!ca_der_read(cert.value, cert.value_len, pos, &sig_alg)
        || sig_alg.tag != 0x30u) {
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    pos += sig_alg.total_len;
    if (!ca_der_read(cert.value, cert.value_len, pos, &sig_val)
        || sig_val.tag != 0x03u || sig_val.value_len < 1u) {
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    pos += sig_val.total_len;
    if (pos != cert.value_len) return TILEFINCH_CA_BUNDLE_INVALID_CERT;

    /* TBSCertificate fields:
       [0] version OPTIONAL, serialNumber INTEGER, signature SEQUENCE,
       issuer SEQUENCE, validity SEQUENCE, subject SEQUENCE,
       subjectPublicKeyInfo SEQUENCE, [1] issuerUniqueID OPTIONAL,
       [2] subjectUniqueID OPTIONAL, [3] extensions OPTIONAL */
    size_t tpos = 0;
    DerTlv field;
    bool is_v3 = false;
    if (!ca_der_read(tbs.value, tbs.value_len, tpos, &field))
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    if (field.tag == 0xa0u) {
        DerTlv ver;
        if (!ca_der_read(field.value, field.value_len, 0, &ver)
            || ver.tag != 0x02u || ver.value_len != 1u
            || ver.total_len != field.value_len) {
            return TILEFINCH_CA_BUNDLE_INVALID_CERT;
        }
        is_v3 = (ver.value[0] == 2u);
        tpos += field.total_len;
        if (!ca_der_read(tbs.value, tbs.value_len, tpos, &field))
            return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    /* serialNumber (INTEGER) */
    if (field.tag != 0x02u || field.value_len == 0u)
        return TILEFINCH_CA_BUNDLE_INVALID_CERT;
    tpos += field.total_len;
    /* signature, issuer, validity, subject, subjectPublicKeyInfo: 5 SEQUENCEs */
    for (unsigned i = 0; i < 5u; i++) {
        if (!ca_der_read(tbs.value, tbs.value_len, tpos, &field)
            || field.tag != 0x30u) {
            return TILEFINCH_CA_BUNDLE_INVALID_CERT;
        }
        tpos += field.total_len;
    }
    if (!is_v3) return TILEFINCH_CA_BUNDLE_NOT_CA;

    bool found_bc = false;
    bool is_ca = false;
    while (tpos < tbs.value_len) {
        if (!ca_der_read(tbs.value, tbs.value_len, tpos, &field))
            return TILEFINCH_CA_BUNDLE_INVALID_CERT;
        tpos += field.total_len;
        if (field.tag != 0xa3u) continue;
        DerTlv exts;
        if (!ca_der_read(field.value, field.value_len, 0, &exts)
            || exts.tag != 0x30u || exts.total_len != field.value_len) {
            return TILEFINCH_CA_BUNDLE_INVALID_CERT;
        }
        size_t epos = 0;
        while (epos < exts.value_len) {
            DerTlv ext;
            if (!ca_der_read(exts.value, exts.value_len, epos, &ext)
                || ext.tag != 0x30u) {
                return TILEFINCH_CA_BUNDLE_INVALID_CERT;
            }
            epos += ext.total_len;
            DerTlv oid, next, octet;
            size_t fpos = 0;
            if (!ca_der_read(ext.value, ext.value_len, fpos, &oid)
                || oid.tag != 0x06u) {
                return TILEFINCH_CA_BUNDLE_INVALID_CERT;
            }
            fpos += oid.total_len;
            if (!ca_der_read(ext.value, ext.value_len, fpos, &next))
                return TILEFINCH_CA_BUNDLE_INVALID_CERT;
            if (next.tag == 0x01u) {
                if (next.value_len != 1u)
                    return TILEFINCH_CA_BUNDLE_INVALID_CERT;
                fpos += next.total_len;
                if (!ca_der_read(ext.value, ext.value_len, fpos, &octet))
                    return TILEFINCH_CA_BUNDLE_INVALID_CERT;
            } else {
                octet = next;
            }
            if (octet.tag != 0x04u || fpos + octet.total_len != ext.value_len)
                return TILEFINCH_CA_BUNDLE_INVALID_CERT;
            if (oid.value_len == sizeof(ca_oid_basic_constraints)
                && memcmp(oid.value, ca_oid_basic_constraints,
                          sizeof(ca_oid_basic_constraints)) == 0) {
                if (found_bc) return TILEFINCH_CA_BUNDLE_INVALID_CERT;
                found_bc = true;
                if (!ca_check_basic_constraints(
                        octet.value, octet.value_len, &is_ca)) {
                    return TILEFINCH_CA_BUNDLE_INVALID_CERT;
                }
            }
        }
    }
    if (!found_bc || !is_ca) return TILEFINCH_CA_BUNDLE_NOT_CA;
    return TILEFINCH_CA_BUNDLE_OK;
}

static bool ca_line_matches(
    const uint8_t *line, size_t line_len, const char *literal)
{
    size_t lit_len = strlen(literal);
    return line_len == lit_len && memcmp(line, literal, lit_len) == 0;
}

/* Mbed TLS finds PEM boundaries with strstr, anywhere in the text. */
static bool ca_line_contains(
    const uint8_t *line, size_t line_len, const char *needle)
{
    size_t n_len = strlen(needle);
    if (line_len < n_len) return false;
    for (size_t i = 0; i <= line_len - n_len; i++) {
        if (line[i] == (uint8_t) needle[0]
            && memcmp(line + i, needle, n_len) == 0) {
            return true;
        }
    }
    return false;
}

static bool ca_line_has_marker(const uint8_t *line, size_t line_len)
{
    return ca_line_contains(line, line_len, ca_begin_prefix)
        || ca_line_contains(line, line_len, ca_end_prefix);
}

/* Body lines hold only the base64 alphabet and padding: no spaces, tabs or
   stray carriage returns, which Mbed TLS's decoder treats differently. */
static bool ca_body_line_ok(const uint8_t *line, size_t line_len)
{
    for (size_t i = 0; i < line_len; i++) {
        if (line[i] != '=' && ca_b64_value(line[i]) < 0) return false;
    }
    return true;
}

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
/* The transport trusts what mbedtls_x509_crt_parse loads from the same text:
   its PEM reader takes the next header at or after *cursor and the first
   footer after that. Read the next block exactly that way, require the bytes
   the validator decoded, and parse that one certificate alone, so the peak
   is one certificate rather than the whole chain. */
static TilefinchCaBundleError ca_mbedtls_next_block(
    const unsigned char **cursor, const uint8_t *der, size_t der_len)
{
    mbedtls_pem_context pem;
    mbedtls_pem_init(&pem);
    size_t used = 0;
    int rc = mbedtls_pem_read_buffer(
        &pem, ca_begin_cert, ca_end_cert, *cursor, NULL, 0, &used);
    size_t pem_len = 0;
    const unsigned char *pem_der =
        rc == 0 ? mbedtls_pem_get_buffer(&pem, &pem_len) : NULL;
    TilefinchCaBundleError err = TILEFINCH_CA_BUNDLE_OK;
    if (rc == MBEDTLS_ERR_PEM_ALLOC_FAILED) {
        err = TILEFINCH_CA_BUNDLE_NO_MEMORY;
    } else if (rc != 0 || pem_der == NULL || pem_len != der_len
               || memcmp(pem_der, der, der_len) != 0) {
        err = TILEFINCH_CA_BUNDLE_INVALID_PEM;
    } else {
        mbedtls_x509_crt crt;
        mbedtls_x509_crt_init(&crt);
        int parsed = mbedtls_x509_crt_parse_der_nocopy(&crt, der, der_len);
        mbedtls_x509_crt_free(&crt);
        if (parsed == MBEDTLS_ERR_X509_ALLOC_FAILED)
            err = TILEFINCH_CA_BUNDLE_NO_MEMORY;
        else if (parsed != 0)
            err = TILEFINCH_CA_BUNDLE_INVALID_CERT;
    }
    mbedtls_pem_free(&pem);
    *cursor += used;
    return err;
}

/* After the last block the reader must find nothing more. */
static bool ca_mbedtls_no_more_blocks(const unsigned char *cursor)
{
    mbedtls_pem_context pem;
    mbedtls_pem_init(&pem);
    size_t used = 0;
    int rc = mbedtls_pem_read_buffer(
        &pem, ca_begin_cert, ca_end_cert, cursor, NULL, 0, &used);
    mbedtls_pem_free(&pem);
    return rc == MBEDTLS_ERR_PEM_NO_HEADER_FOOTER_PRESENT;
}
#endif

bool tilefinch_ca_bundle_validate_bytes(
    const uint8_t *data, size_t length, TilefinchCaBundleSummary *summary)
{
    if (data == NULL || length == 0u)
        return ca_fail(summary, length, 0, TILEFINCH_CA_BUNDLE_EMPTY);
    if (length > TILEFINCH_CA_BUNDLE_MAX_BYTES)
        return ca_fail(summary, length, 0, TILEFINCH_CA_BUNDLE_TOO_LARGE);
    if (memchr(data, '\0', length) != NULL || data[length] != '\0')
        return ca_fail(summary, length, 0, TILEFINCH_CA_BUNDLE_INVALID_PEM);

    uint8_t *der = malloc(CA_DER_MAX_BYTES);
    if (der == NULL)
        return ca_fail(summary, length, 0, TILEFINCH_CA_BUNDLE_NO_MEMORY);
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    const unsigned char *mbedtls_cursor = data;
#endif

    TilefinchCaBundleError err = TILEFINCH_CA_BUNDLE_OK;
    bool in_cert = false;
    size_t body_start = 0;
    size_t certs = 0;
    size_t pos = 0;
    while (pos < length && err == TILEFINCH_CA_BUNDLE_OK) {
        size_t line_start = pos;
        while (pos < length && data[pos] != '\n') pos++;
        size_t line_end = pos;
        if (pos < length) pos++;
        /* LF or CRLF: one carriage return belongs to the line end. */
        if (line_end > line_start && data[line_end - 1u] == '\r')
            line_end--;
        const uint8_t *line = data + line_start;
        size_t line_len = line_end - line_start;

        if (!in_cert) {
            if (ca_line_matches(line, line_len, ca_begin_cert)) {
                if (certs >= TILEFINCH_CA_BUNDLE_MAX_CERTS) {
                    err = TILEFINCH_CA_BUNDLE_TOO_MANY_CERTS;
                } else {
                    in_cert = true;
                    body_start = pos;
                }
            } else if (ca_line_has_marker(line, line_len)) {
                err = TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK;
            }
        } else if (ca_line_matches(line, line_len, ca_end_cert)) {
            size_t der_len = 0;
            if (!ca_decode_base64(
                    data + body_start, line_start - body_start,
                    der, CA_DER_MAX_BYTES, &der_len)) {
                err = TILEFINCH_CA_BUNDLE_INVALID_PEM;
            } else {
                err = ca_validate_x509_der(der, der_len);
            }
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
            if (err == TILEFINCH_CA_BUNDLE_OK)
                err = ca_mbedtls_next_block(&mbedtls_cursor, der, der_len);
#endif
            if (err == TILEFINCH_CA_BUNDLE_OK) certs++;
            in_cert = false;
        } else if (!ca_body_line_ok(line, line_len)) {
            err = TILEFINCH_CA_BUNDLE_INVALID_PEM;
        }
    }
    free(der);
    if (err == TILEFINCH_CA_BUNDLE_OK && in_cert)
        err = TILEFINCH_CA_BUNDLE_INVALID_PEM;
    if (err == TILEFINCH_CA_BUNDLE_OK && certs == 0u)
        err = TILEFINCH_CA_BUNDLE_EMPTY;
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (err == TILEFINCH_CA_BUNDLE_OK
        && !ca_mbedtls_no_more_blocks(mbedtls_cursor)) {
        err = TILEFINCH_CA_BUNDLE_INVALID_PEM;
    }
#endif
    if (err != TILEFINCH_CA_BUNDLE_OK)
        return ca_fail(summary, length, certs, err);

    if (summary != NULL) {
        _Static_assert(sizeof(summary->sha256) == TILEFINCH_SHA256_DIGEST_BYTES,
                       "the summary carries one SHA-256 digest");
        if (!tilefinch_sha256_digest(data, length, summary->sha256)) {
            return ca_fail(summary, length, certs,
                           TILEFINCH_CA_BUNDLE_IO_ERROR);
        }
        summary->bytes = length;
        summary->cert_count = certs;
        summary->error = TILEFINCH_CA_BUNDLE_OK;
    }
    return true;
}

bool tilefinch_ca_bundle_validate_file(
    const char *path, size_t max_bytes, TilefinchCaBundleSummary *summary)
{
    if (path == NULL || path[0] == '\0')
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_MISSING);
    if (max_bytes == 0u || max_bytes > TILEFINCH_CA_BUNDLE_MAX_BYTES)
        max_bytes = TILEFINCH_CA_BUNDLE_MAX_BYTES;

#if defined(__PSP__)
    SceIoStat stat_info;
    memset(&stat_info, 0, sizeof(stat_info));
    if (sceIoGetstat(path, &stat_info) < 0)
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_MISSING);
    if (FIO_S_ISDIR(stat_info.st_mode))
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_MISSING);
    if (stat_info.st_size <= 0)
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_EMPTY);
    if ((uint64_t) stat_info.st_size > (uint64_t) max_bytes) {
        return ca_fail(summary, (size_t) stat_info.st_size, 0,
                       TILEFINCH_CA_BUNDLE_TOO_LARGE);
    }
    size_t expected = (size_t) stat_info.st_size;
    /* One spare byte for the terminator the validator reads. */
    uint8_t *buffer = malloc(expected + 1u);
    if (buffer == NULL)
        return ca_fail(summary, expected, 0, TILEFINCH_CA_BUNDLE_NO_MEMORY);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) {
        free(buffer);
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_MISSING);
    }
    size_t offset = 0;
    while (offset < expected) {
        int got = sceIoRead(fd, buffer + offset, (int) (expected - offset));
        if (got <= 0 || (size_t) got > expected - offset) {
            (void) sceIoClose(fd);
            free(buffer);
            return ca_fail(summary, offset, 0, TILEFINCH_CA_BUNDLE_IO_ERROR);
        }
        offset += (size_t) got;
    }
    uint8_t extra = 0;
    int tail = sceIoRead(fd, &extra, 1);
    (void) sceIoClose(fd);
    if (tail != 0) {
        free(buffer);
        return ca_fail(summary, offset + 1u, 0, TILEFINCH_CA_BUNDLE_TOO_LARGE);
    }
    buffer[offset] = '\0';
    bool ok = tilefinch_ca_bundle_validate_bytes(buffer, offset, summary);
    free(buffer);
    return ok;
#else
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ca_fail(summary, 0, 0,
                       errno == ENOENT ? TILEFINCH_CA_BUNDLE_MISSING
                                       : TILEFINCH_CA_BUNDLE_IO_ERROR);
    }
    /* One byte past the ceiling shows an oversized file; an accepted
       length leaves that byte for the terminator the validator reads. */
    uint8_t *buffer = malloc(max_bytes + 1u);
    if (buffer == NULL) {
        fclose(file);
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_NO_MEMORY);
    }
    size_t got = fread(buffer, 1u, max_bytes + 1u, file);
    bool io_error = ferror(file) != 0;
    fclose(file);
    if (io_error) {
        free(buffer);
        return ca_fail(summary, got, 0, TILEFINCH_CA_BUNDLE_IO_ERROR);
    }
    if (got == 0u) {
        free(buffer);
        return ca_fail(summary, 0, 0, TILEFINCH_CA_BUNDLE_EMPTY);
    }
    if (got > max_bytes) {
        free(buffer);
        return ca_fail(summary, got, 0, TILEFINCH_CA_BUNDLE_TOO_LARGE);
    }
    buffer[got] = '\0';
    bool ok = tilefinch_ca_bundle_validate_bytes(buffer, got, summary);
    free(buffer);
    return ok;
#endif
}

const char *tilefinch_ca_bundle_error_name(TilefinchCaBundleError error)
{
    switch (error) {
    case TILEFINCH_CA_BUNDLE_OK: return "ok";
    case TILEFINCH_CA_BUNDLE_MISSING: return "missing";
    case TILEFINCH_CA_BUNDLE_TOO_LARGE: return "too-large";
    case TILEFINCH_CA_BUNDLE_EMPTY: return "empty";
    case TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK: return "forbidden-block";
    case TILEFINCH_CA_BUNDLE_INVALID_PEM: return "invalid-pem";
    case TILEFINCH_CA_BUNDLE_INVALID_CERT: return "invalid-cert";
    case TILEFINCH_CA_BUNDLE_NOT_CA: return "not-ca";
    case TILEFINCH_CA_BUNDLE_TOO_MANY_CERTS: return "too-many-certs";
    case TILEFINCH_CA_BUNDLE_IO_ERROR: return "io-error";
    case TILEFINCH_CA_BUNDLE_NO_MEMORY: return "no-memory";
    default: return "unknown";
    }
}
