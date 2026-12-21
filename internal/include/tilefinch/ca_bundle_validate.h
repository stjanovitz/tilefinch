#ifndef TILEFINCH_CA_BUNDLE_VALIDATE_H
#define TILEFINCH_CA_BUNDLE_VALIDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The owned PSP transport holds the trusted bundle in a fixed 64 KiB buffer. */
#define TILEFINCH_CA_BUNDLE_MAX_BYTES (64u * 1024u)
#define TILEFINCH_CA_BUNDLE_MAX_CERTS 64u

typedef enum {
    TILEFINCH_CA_BUNDLE_OK = 0,
    TILEFINCH_CA_BUNDLE_MISSING,
    TILEFINCH_CA_BUNDLE_TOO_LARGE,
    TILEFINCH_CA_BUNDLE_EMPTY,
    TILEFINCH_CA_BUNDLE_FORBIDDEN_BLOCK,
    TILEFINCH_CA_BUNDLE_INVALID_PEM,
    TILEFINCH_CA_BUNDLE_INVALID_CERT,
    TILEFINCH_CA_BUNDLE_NOT_CA,
    TILEFINCH_CA_BUNDLE_TOO_MANY_CERTS,
    TILEFINCH_CA_BUNDLE_IO_ERROR,
    /* An allocation was refused: says nothing about the file. */
    TILEFINCH_CA_BUNDLE_NO_MEMORY
} TilefinchCaBundleError;

typedef struct {
    size_t bytes;
    size_t cert_count;
    TilefinchCaBundleError error;
    /* SHA-256 of the validated bytes; set only when validation passes, for
       fetch_set_pinned_ca_bundle_path. */
    uint8_t sha256[32];
} TilefinchCaBundleSummary;

/* Validate an in-memory PEM root CA bundle. data[length] must be a readable
   NUL byte: the owned transport's Mbed TLS PEM reader scans C strings, and
   the validator reads the text the same way.

   The bundle is a sequence of exact "-----BEGIN CERTIFICATE-----" ...
   "-----END CERTIFICATE-----" lines (LF or CRLF) around base64 lines with
   no spaces or tabs. Text between blocks is accepted as a comment, as in
   ordinary CA bundles, unless it contains "-----BEGIN " or "-----END "
   anywhere: a boundary marker that is not a whole header or footer line is
   refused, so no reader can find a block the validator skipped. Every block
   must decode to an X.509 v3 certificate with BasicConstraints cA=TRUE.
   Embedded NUL bytes, private keys and any other PEM block type, empty input
   and inputs over the byte or certificate ceilings are refused. With the owned
   transport each block is also read by Mbed TLS's own PEM reader, which
   must yield the same certificate bytes and the same number of blocks, and
   parsed alone by Mbed TLS. */
bool tilefinch_ca_bundle_validate_bytes(
    const uint8_t *data, size_t length, TilefinchCaBundleSummary *summary);

/* Read and validate a PEM root CA bundle file without seeking (sceIo* on PSP).
   max_bytes is clamped to TILEFINCH_CA_BUNDLE_MAX_BYTES when 0 or larger.
   Holds the file (plus its terminator), one decoded certificate and, with
   the owned transport, one Mbed TLS copy of it at a time. */
bool tilefinch_ca_bundle_validate_file(
    const char *path, size_t max_bytes, TilefinchCaBundleSummary *summary);

const char *tilefinch_ca_bundle_error_name(TilefinchCaBundleError error);

#endif
