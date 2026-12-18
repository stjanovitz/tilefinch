/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_HOST_H
#define TILEFINCH_HOST_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    TILEFINCH_PAGE_DIALOG_ALERT = 0,
    TILEFINCH_PAGE_DIALOG_CONFIRM,
    TILEFINCH_PAGE_DIALOG_PROMPT
} TilefinchPageDialogKind;

typedef enum {
    /* Frontend dismissal or cancel: alert returns, confirm is false,
       prompt is null. */
    TILEFINCH_PAGE_DIALOG_OUTCOME_DISMISSED = 0,
    /* Accepted (alert, confirm) or submitted text (prompt). */
    TILEFINCH_PAGE_DIALOG_OUTCOME_ACCEPTED,
    /* "Don't let this page show dialogs": dismissed, and every later call
       in this page load is refused. */
    TILEFINCH_PAGE_DIALOG_OUTCOME_SUPPRESS,
    /* Leave the page: dismissed and suppressed; the frontend then goes Back
       (or stops the load) once the page's script has returned. */
    TILEFINCH_PAGE_DIALOG_OUTCOME_LEAVE
} TilefinchPageDialogOutcome;

typedef struct {
    TilefinchPageDialogKind kind;
    /* Lower-case ASCII host, with ":port" when the URL names one; empty
       when the document has no host (an opaque origin, a data: URL), which
       a frontend titles "This page says". */
    const char *host;
    /* Sanitized plain text: at most TILEFINCH_PAGE_DIALOG_MESSAGE_LINES lines
       separated by '\n', no control or bidi-override characters. */
    const char *message;
    /* prompt() only: the sanitized single-line default value. */
    const char *default_value;
    /* Offer "Don't let this page show dialogs" (the second dialog on). */
    bool offer_suppress;
} TilefinchPageDialogRequest;

typedef struct {
    TilefinchPageDialogOutcome outcome;
    /* prompt(): the frontend writes the accepted text here, NUL-terminated,
       at most text_capacity bytes including the terminator. */
    char *text;
    size_t text_capacity;
} TilefinchPageDialogResponse;

/* Supply named assets to the embedding SDK (local HTML and bundled fonts).
   First call: destination is NULL, capacity is the admission limit; set
   *length to the asset size. Second call: fill exactly capacity bytes and
   set *length to the bytes written. Never retain either pointer. False
   refuses this read; the SDK does not retry the path on the filesystem. */
typedef bool (*TilefinchAssetReader)(void *context, const char *name,
                                     void *destination, size_t capacity, size_t *length);

/* Optional owner-thread HTTP driver. All request pointers are borrowed
   for open() only. Send exactly one hop: do not follow redirects or add
   ambient cookies, credentials or caching. Verify HTTPS and honor the
   public-address restriction (including after DNS resolution); refuse
   anything you cannot enforce. Honor timeout_ms and the response ceiling. */
typedef struct {
    const char *url, *method;
    const char *const *headers; /* name: value, no line terminators */
    size_t header_count;
    const void *body;
    size_t body_length, maximum_bytes;
    long timeout_ms;
    bool public_only, raw_gzip;
} TilefinchHttpRequest;

typedef enum {
    TILEFINCH_HTTP_ERROR, TILEFINCH_HTTP_WAIT, TILEFINCH_HTTP_HEADERS,
    TILEFINCH_HTTP_DATA, TILEFINCH_HTTP_DONE
} TilefinchHttpState;

typedef struct {
    void *(*open)(void *context, const TilefinchHttpRequest *request);
    /* Return HEADERS once, setting status and writing all field lines
       (LF or CRLF, no status line) into the supplied buffer. Then return
       nonempty DATA chunks (decoded unless raw_gzip), then DONE. Set
       *written for HEADERS and DATA. WAIT means no progress. Do not block
       longer than wait_ms (zero for cooperative calls). Never retain data. */
    TilefinchHttpState (*read)(void *context, void *handle, void *data,
        size_t capacity, size_t *written, unsigned *status, unsigned wait_ms);
    /* Exactly once after every successful open, including cancellation. */
    void (*close)(void *context, void *handle);
} TilefinchHttpTransport;

/* Virtual storage for profiles, tab sessions, site data, script caches,
   managed downloads and (unless read_asset overrides it) local assets.
   One private namespace per context. All operations are synchronous. */
typedef enum {
    TILEFINCH_STORE_ERROR, TILEFINCH_STORE_MISSING, TILEFINCH_STORE_FILE,
    TILEFINCH_STORE_DIRECTORY
} TilefinchStoreKind;
typedef struct {
    size_t struct_size; /* sizeof(TilefinchStorage); append callbacks only. */
    /* Directories need a stable, nonzero identity shared by all aliases. */
    TilefinchStoreKind (*info)(void *context, const char *path,
                               uint64_t *length, uint64_t *identity);
    /* Modes: rb, wb, ab, r+b, w+b. Offset I/O; honor truncation on open.
       The returned handle belongs to the host until close. */
    void *(*open)(void *context, const char *path, const char *mode);
    /* Read: zero at EOF, SIZE_MAX on error. Write: all bytes or fail.
       Writes must be visible on return. Close also reports commit errors. */
    size_t (*read)(void *context, void *file, uint64_t offset, void *bytes, size_t capacity);
    bool (*write)(void *context, void *file, uint64_t offset, const void *bytes, size_t count);
    bool (*close)(void *context, void *file);
    bool (*make_directory)(void *context, const char *path);
    bool (*remove)(void *context, const char *path);
    /* Atomic rename. Do not change either object on failure. */
    bool (*rename)(void *context, const char *from, const char *to);
    /* Advance the host cursor (initially zero); one terminated basename,
       empty for end. No directory handle is retained after this call. */
    bool (*next)(void *context, const char *directory, uint64_t *cursor,
                 char *name, size_t capacity);
    /* Required for downloads; omit to deny new transfers. */
    bool (*free_space)(void *context, const char *directory, uint64_t *available);
} TilefinchStorage;

/* All callbacks are optional. The host owns context and preferred_language
   strings until shutdown. Do not reenter the view. Clocks and logging may
   run on workers. HTML dialogs are synchronous: return false to decline;
   never retain the borrowed request or answer data. */
typedef struct {
    size_t struct_size; /* sizeof(TilefinchHostServices); append callbacks only. */
    void *context;
    uint64_t (*wall_time_ns)(void *context);
    uint64_t (*monotonic_time_ns)(void *context);
    uint64_t (*monotonic_time_us)(void *context);
    const char *(*preferred_language)(void *context);
    void (*log_message)(void *context, const char *message);
    bool (*page_dialog)(void *context, const TilefinchPageDialogRequest *request,
                        TilefinchPageDialogResponse *response);
    bool (*confirm_draft_loss)(void *context);
    /* Signal the owner's event loop only; may run on a transport worker.
       Coalesce duplicate signals. Do not call the library in this callback. */
    void (*wake)(void *context);
    TilefinchAssetReader read_asset;
    /* All three or none. Never fall back to curl on driver refusal. */
    TilefinchHttpTransport http;
    /* Optional complete table; copied at context creation. */
    const TilefinchStorage *storage;
} TilefinchHostServices;

#endif
