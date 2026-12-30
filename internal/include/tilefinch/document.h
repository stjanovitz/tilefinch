#ifndef TILEFINCH_DOCUMENT_H
#define TILEFINCH_DOCUMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <lexbor/html/html.h>
#include <lexbor/html/tokenizer.h>

#include "tilefinch/budget.h"
#include "tilefinch/runtime_types.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/sha256.h"
#include "tilefinch/text_encoding.h"

typedef struct DocumentControlState DocumentControlState;
typedef struct DocumentNonceSlot DocumentNonceSlot;
typedef struct DocumentNonceRegistry DocumentNonceRegistry;
typedef struct DocumentAdoptedSheets DocumentAdoptedSheets;
typedef struct ImageNoscriptStore ImageNoscriptStore;
typedef struct DocumentRegisteredProperty {
    struct DocumentRegisteredProperty *next;
    const char *name;
    const char *initial_value;
    bool inherits;
    bool length_syntax;
} DocumentRegisteredProperty;
typedef struct MediaDeclaredVideoCache MediaDeclaredVideoCache;

/* A field's text lives in the page budget, which decides how long it may
   grow. This stops only a runaway page, and never sizes an array. */
#define DOCUMENT_CONTROL_VALUE_LIMIT (1024u * 1024u)

/* A fixed-size, allocation-free rollback record for one native value edit.
   The controller takes this after beforeinput author work has settled and
   restores it if refresh or relayout cannot publish the edit. */
typedef struct {
    bool valid;
    bool state_present;
    bool value_present;
    bool default_value_known;
    bool transaction_active;
    size_t value_length;
    size_t value_capacity;
    lxb_dom_node_t *node;
    /* Borrowed until transaction_set detaches it. Only an active
       transaction owns the buffer. No per-field copy on form reset. */
    char *retained_value;
} DocumentControlValueSnapshot;

/* A compact rollback record for the live checkedness override. Native
   checkbox/radio defaults can touch up to the bounded group size, so this
   deliberately stays allocation-free and small enough for a fixed array. */
typedef struct {
    bool valid;
    bool state_present;
    int8_t checked_state;
    lxb_dom_node_t *node;
} DocumentControlCheckedSnapshot;

typedef struct {
    Budget *budget;
    char *markup;
    size_t length;
    size_t capacity;
    size_t source_text_bytes;
    /* Bounded semantic-action census retained with the serialized body so a
       later parser prefix can replace an earlier text-only rollback source. */
    size_t source_action_count;
} DocumentBodySnapshot;

/* MutationObserver records for nodes the HTML parser inserts. While an
   observer can see childList changes (armed), each parser insertion into the
   connected tree is journaled in order with its insertion-time siblings; the
   script runtime turns the journal into childList records at the microtask
   checkpoint the parser performs before a parser-blocking script, and once
   more after EOF. Nothing is recorded and nothing is allocated while unarmed.

   The journal is bounded. Past DOCUMENT_PARSER_INSERTION_LIMIT entries an
   insertion is folded into a subtree root {parent, first}: "parent gained
   the children from first onward, and anything inside them". Because the
   tree builder only appends to open elements, every later insertion under
   that parent is covered. A root is delivered as one record per child of the
   run (within the same limit), or, past it, as a record naming the parent
   itself as added so a subtree scan still reaches everything. When the root
   slots run out they collapse into one root at the common ancestor. */
#define DOCUMENT_PARSER_INSERTION_LIMIT 256u
#define DOCUMENT_PARSER_INSERTION_ROOT_LIMIT 16u

typedef struct {
    lxb_dom_node_t *parent;
    lxb_dom_node_t *node;
    lxb_dom_node_t *previous;
    lxb_dom_node_t *next;
} DocumentParserInsertion;

typedef struct {
    lxb_dom_node_t *parent;
    lxb_dom_node_t *first;
} DocumentParserInsertionRoot;

typedef struct {
    DocumentParserInsertion *entries;
    size_t count;
    size_t capacity;
    DocumentParserInsertionRoot roots[DOCUMENT_PARSER_INSERTION_ROOT_LIMIT];
    size_t root_count;
    /* Cumulative diagnostics: insertions journaled exactly, and insertions
       that could only be reported through a coalesced subtree root. */
    size_t recorded;
    size_t coalesced;
    bool armed;
} DocumentParserInsertionJournal;

typedef struct {
    Budget *budget;
    BudgetAllocationOwner allocation_owner;
    TilefinchContentSecurityPolicy content_security_policy;
    lxb_html_document_t *html;
    char *title;
    char *body_text;
    size_t node_count;
    /* No fewer than the nodes in the tree now: node_count and what script
       markup may have added since (document_admit_markup). */
    size_t node_bound;
    size_t element_count;
    size_t text_node_count;
    size_t attribute_count;
    size_t attribute_value_bytes;
    /* Attribute-only script mutations skip the whole-document refresh, so
       the two totals above may lag until document_refresh_attribute_totals()
       or the next full refresh. Nothing but diagnostics reads them. */
    bool attribute_totals_stale;
    bool feed_view; /* Native RSS/Atom conversion, never an author attribute. */
    size_t text_bytes;
    size_t body_text_node_count;
    size_t body_text_length;
    /* Visible-text ranges observed by the existing parser statistics pass.
       The PSP frontend uses this compact hint to attach installed fallback
       packs lazily; it is not serialized and causes no storage I/O here. */
    uint16_t glyph_script_mask;
    /* Conservative 256-codepoint page bloom from the same visible-text
       census. Used only to prioritize bounded web-font subset admission. */
    uint64_t font_text_pages;
    /* The page most of that text is on, as the bloom's bit number. */
    uint8_t font_primary_page;
    bool font_script_letters_present;
    /* The same pass's usage census, for the in-page language-pack offer. */
    DocumentGlyphCensus glyph_census;
    /* Existing parser-census fact that keeps ordinary LTR pages out of the
       paragraph bidi pipeline without a second DOM walk. */
    bool bidi_text_present;
    /* An authored `dir` boundary can require visual reordering even when its
       current text is ASCII. Keep that uncommon fact separate so ordinary
       documents still bypass bidi before style/layout work. */
    bool bidi_markup_present;
    /* Monotonic connected-content identity. Layout-owned document caches use
       this instead of rescanning the complete DOM on every relayout. */
    uint64_t content_generation;
    uint64_t inline_container_units_generation;
    bool inline_container_units_present;
    /* The connected first <base href> freezes its resolved URL when it first
       becomes authoritative. The exact href snapshot distinguishes later
       attribute changes without re-resolving an unchanged relative href
       after history.pushState/replaceState. */
    lxb_dom_node_t *base_element;
    char *base_href_snapshot;
    size_t base_href_snapshot_length;
    char *frozen_base_url;
    /* Live form values are properties, not content attributes. Keep the
       bounded renderer-facing state beside the native DOM so script changes
       repaint without making input.getAttribute("value") lie. */
    DocumentControlState *control_states;
    size_t control_state_count;
    /* A refused value whose record memory refused too. */
    bool control_value_lost;
    size_t parser_form_owner_count;
    /* Aggregate parser/refresh fact used to keep ordinary pointer motion out
       of the JavaScript realm when no authored mouse/pointer attribute can
       observe it. Dynamic attribute mutations conservatively reopen the JS
       probe from the bootstrap side. */
    bool pointer_event_attributes_present;
    bool authored_constraints_present;
    /* Aggregate authored focus intent. The engine carries one bounded
       post-layout autofocus obligation only for documents that need it. */
    bool autofocus_attribute_present;
    /* Parsed with scripting explicitly disabled (JavaScript off for this
       page): <noscript> holds ordinary elements and renders. Documents built
       any other way keep the scripting-aware rule that hides it. */
    bool noscript_rendered;
    bool noscript_present;
    /* A script realm has been given this document, so its element geometry
       can be read (getClientRects). Layouts of it record inline fragments
       only then; script-free pages never pay for the table. */
    bool script_realm_bound;
    /* Lazily populated, page-lifetime declaration cache. Keeping this on the
       retained document gives layout, image discovery, Reader and activation
       one immutable selection without rescanning large data scripts. */
    MediaDeclaredVideoCache *declared_video_cache;
    uint32_t declared_video_discovery_count;
    bool declared_video_cache_scanned;
    bool declared_video_cache_found;
    /* media_declared_video_keep_parsed ran for this document. */
    bool declared_video_kept_checked;
    /* Scans media_declared_video_keep_closed has taken (it is capped). */
    uint8_t declared_video_keep_scans;
    /* The best stream references in the last JSON/playlist responses the
       page's own scripts fetched (media_json_response_remember): an
       optional, page-lifetime memo of short records, freed first when the
       Budget needs room. */
    struct MediaJsonResponse *media_json_responses[8];
    uint8_t media_json_response_next;
    uint32_t media_json_response_generation;
    /* Native recovery controls are identified by provenance, never by their
       public diagnostic attributes. Author markup may use the same attribute
       spelling without acquiring browser-chrome activation semantics. */
    lxb_dom_node_t *declared_video_card_node;
    lxb_dom_node_t *reader_declared_video_card_node;
    DocumentParserInsertionJournal parser_insertions;
    /* Shadow roots the markup declared (<template shadowrootmode>) and
       script has not taken up yet: carriers, already in the tree. */
    struct DocumentDeclaredShadowRoot *declared_shadow_roots;
    size_t declared_shadow_root_count;
    size_t declared_shadow_root_capacity;
    /* [[CryptographicNonce]] slots; see document_element_nonce(). */
    DocumentNonceRegistry *nonce_registry;
    /* Constructed stylesheets and the adoptedStyleSheets lists naming them;
       see document_adopted_sheets_active(). NULL until a page adopts one. */
    DocumentAdoptedSheets *adopted_sheets;
    DocumentRegisteredProperty *registered_properties;
    uint16_t registered_property_count;
    struct DocumentCssomSheets *cssom_sheets;
    /* Set once the page's own loaders have had their chance and its
       <noscript> image fallback may fill the placeholders they left empty
       (image_noscript_arm); NULL until then. */
    ImageNoscriptStore *noscript_images;
    /* The document's character encoding (a TilefinchEncoding). Zero is
       UTF-8, the default for documents not built by a sniffing parser. */
    uint8_t encoding;
    /* The process-wide frame-container insertion count when this document's
       parse began; see document_frames_impossible(). */
    uint64_t frame_insertions_at_parse;
    uint64_t noscript_insertions_seen;
    /* The process-wide <meta> insertion count at this document's last meta
       policy scan (document_apply_meta_csp). */
    uint64_t meta_insertions_seen;
    /* Told when a <meta> policy joins content_security_policy, so a realm
       created earlier can adopt the restriction (eval is decided per
       realm). Set by the realm that owns the document. */
    void (*content_security_policy_changed)(void *opaque);
    void *content_security_policy_changed_opaque;
    /* Copies the bytes and type of a picture out of the realm that made its
       blob: address; answers a DataUrlDecodeResult. Set by the realm that
       owns the document. */
    int (*picture_blob)(void *opaque, Budget *budget,
                        uint64_t source_hash, const char *source,
                        size_t length, size_t maximum, unsigned char **body,
                        size_t *body_length, char *type, size_t capacity);
    void *picture_blob_opaque;
    /* Classic deferred/async requests prepared at their parser end tag.
       A later meta policy does not judge that exact target. Missing or
       refused records grant nothing; retired nodes lose their records. */
    struct {
        const void *node;
        uint8_t target_digest[TILEFINCH_SHA256_DIGEST_BYTES];
        uint8_t policies_before;
    } meta_csp_prepared[16];
    /* Advances when document.write() may have inserted nodes: before each
       script a write closes and when a write() returns. A realm's DOM
       caches (its DOM version) follow it, since a script's own write()
       changes the tree under the caches it filled. */
    uint64_t parser_writes;
    /* The addresses control values were written at since layouts were last
       compared: painted text borrows them, so the same address may hold
       other text. An end of 0 means none. */
    uintptr_t control_writes_start;
    uintptr_t control_writes_end;
} PocDocument;

static inline bool document_is_declared_video_card(
    const PocDocument *document, const lxb_dom_node_t *node)
{
    return document != NULL && node != NULL
        && (node == document->declared_video_card_node
            || node == document->reader_declared_video_card_node);
}


/* Whether `node` is an element whose local name is the static lexbor tag
   `tag`. Every element's local name is interned lower-case and a name in
   lexbor's static table always takes that table's id, so this is exactly
   the old test of document_element_name() against the tag's lower-case
   name, with or without case folding, in any namespace (SVG <a> is
   LXB_TAG_A like HTML <a>); a custom element never has a static id.
   tests/test_layout_shared_models.c checks that equivalence for every
   static tag. */
static inline bool document_node_is_tag(const lxb_dom_node_t *node,
                                        lxb_tag_id_t tag)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->local_name == tag;
}

/* Whether `node` is `ancestor` or lies inside it (parent links only, so
   not through a shadow host). */
static inline bool document_node_within(const lxb_dom_node_t *node,
                                        const lxb_dom_node_t *ancestor)
{
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at == ancestor) return true;
    }
    return false;
}

/* Replaces `element`'s children with parsed `markup`, as innerHTML does. */
typedef bool (*DocumentInnerHtmlReplaceCallback)(
    void *opaque, PocDocument *document, lxb_dom_node_t *element,
    const char *markup, size_t length);

typedef bool (*DocumentBodySnapshotReplaceCallback)(
    void *opaque, PocDocument *document,
    const char *markup, size_t length);

typedef struct {
    bool declared;
    bool device_width;
    bool fixed_width;
    int layout_width;
    int scale_numerator;
    int scale_denominator;
} MobileViewport;

/* Chromium's kCMaxWriteRecursionDepth: a write() nested deeper is
   ignored. */
#define DOCUMENT_PARSER_WRITE_DEPTH_LIMIT 21u
/* Written input that waits behind a pending parsing-blocking script. */
#define DOCUMENT_PARSER_WRITE_PENDING_LIMIT (256u * 1024u)

typedef bool (*DocumentElementClosedCallback)(void *opaque,
                                              PocDocument *document,
                                              lxb_dom_node_t *element);

/* Asked while an inline script's text streams in: whether a script of
   `bytes` text could still be admitted. False drops the text (it is
   recorded as truncated, as the inline-script limit does), so a script
   that cannot run is never buffered. `may_collect` is true while the
   callback may still spend this script's one garbage collection; it is
   cleared when the callback spends it. */
typedef bool (*DocumentInlineScriptAdmitCallback)(void *opaque,
                                                  lxb_dom_node_t *script,
                                                  size_t bytes,
                                                  bool *may_collect);

/* A parser transaction has a distinct DOM allocation owner until
   document_parser_finish transfers the completed document to its caller.
   This keeps an aborted pumpable candidate from reclaiming incumbent DOM
   allocations made while the candidate is paused. DOM work performed by
   parser callbacks remains candidate-owned; callback-created non-DOM
   consumers must still be destroyed before document_parser_abort. Aborting
   does not traverse Lexbor's potentially partial state after an allocation
   failure. */
typedef struct {
    PocDocument document;
    Budget *budget;
    size_t bytes_fed;
    size_t chunks_fed;
    lxb_html_tokenizer_t *tokenizer;
    lxb_html_tokenizer_token_f original_token_callback;
    void *original_token_context;
    DocumentElementClosedCallback element_closed;
    void *element_closed_opaque;
    DocumentInlineScriptAdmitCallback inline_script_admit;
    void *inline_script_admit_opaque;
    /* The script whose one admission collection has been spent. */
    const lxb_dom_node_t *inline_admit_collected_script;
    size_t retained_json_script_bytes;
    size_t maximum_json_script_bytes;
    size_t retained_current_script_bytes;
    size_t maximum_inline_script_bytes;
    lxb_dom_node_t *current_script_node;
    lxb_dom_node_t *truncated_script_nodes[64];
    size_t truncated_script_count;
    bool truncated_script_overflow;
    bool discard_inert_script_text;
    bool scripting_enabled;
    /* A navigation's page document: <meta> policies apply as parsed. */
    bool apply_meta_csp;
    bool active;
    bool failed;
    bool input_ended;
    /* Encoding sniffing (HTML 13.2.3): BOM, then the transport charset,
       then a <meta> prescan of the first 1024 bytes, then UTF-8. Bytes are
       never held back: while fewer than 1024 have arrived and all were
       ASCII, a declaration found later in that window still switches the
       decoder. */
    TilefinchDecoder decoder;
    uint8_t transport_encoding;
    bool encoding_decided;
    bool encoding_tentative;
    bool input_ascii;
    size_t encoding_skip;
    unsigned char *prescan_bytes;
    size_t prescan_length;
    /* Script execution and document.write() (HTML 13.2.6 "script" end
       tag, 8.4.3 document.write). A closed <script> stops Lexbor right
       after its end tag (`closed_script`, `stop_at`, `resume_state`), so
       the closed callback runs between Lexbor calls and whatever the
       script writes is fed to Lexbor at that point of the input: the
       insertion point. `executing` lists the scripts whose callback is
       running, innermost last. A parser-blocking external script closed
       inside a write() is the pending parsing-blocking script
       (`blocking_script`): it runs once no write() is active, and until
       then written input waits in `pending_input`, `insertion` bytes of
       it before the insertion point. */
    lxb_dom_node_t *closed_script;
    const unsigned char *stop_at;
    lxb_html_tokenizer_state_f resume_state;
    lxb_dom_node_t *executing[DOCUMENT_PARSER_WRITE_DEPTH_LIMIT + 2];
    size_t executing_count;
    lxb_dom_node_t *blocking_script;
    char *pending_input;
    size_t pending_length;
    size_t pending_capacity;
    /* Waiting input taken out for parsing, counted against the limit. */
    size_t pending_reserved;
    size_t insertion;
    unsigned write_depth;
    bool write_too_deep;
    bool draining;
} DocumentParser;

typedef enum {
    /* No parser-executed script is running: write() has no insertion
       point here and takes its other path. */
    DOCUMENT_WRITE_NO_INSERTION_POINT = 0,
    /* Inserted at the insertion point (and parsed up to it, or kept
       behind a pending parsing-blocking script). */
    DOCUMENT_WRITE_INSERTED,
    /* Dropped as Chromium does: the write is nested too deeply. */
    DOCUMENT_WRITE_IGNORED,
    /* Input that has to wait would pass DOCUMENT_PARSER_WRITE_PENDING_LIMIT
       or the Budget refused its memory: that input is dropped. */
    DOCUMENT_WRITE_REFUSED,
    /* The parser failed (allocation, or a callback refused the page). */
    DOCUMENT_WRITE_FAILED
} DocumentWriteOutcome;

/* The script element whose closed callback is running on `document`'s
   active parser, innermost first, or NULL. */
lxb_dom_node_t *document_parser_executing_script(PocDocument *document);
/* document.write() of UTF-8 `markup` while `document`'s active parser runs
   a script: inserts it at the insertion point and parses it there, running
   the inline scripts it closes before returning. Nested writes past
   DOCUMENT_PARSER_WRITE_DEPTH_LIMIT are ignored, as in Chromium. */
DocumentWriteOutcome document_parser_write(PocDocument *document,
                                           const char *markup,
                                           size_t length);

bool document_parser_begin(DocumentParser *parser, Budget *budget);
/* Select the HTML parsing model before feeding the first byte.  In
   particular, enabled scripting makes <noscript> raw text as required by the
   HTML tree builder instead of exposing its fallback elements to style and
   layout consumers. */
bool document_parser_set_scripting(DocumentParser *parser, bool enabled);
/* Before any input: apply each <meta http-equiv="Content-Security-Policy">
   in the head as it is parsed (document_apply_meta_csp). */
bool document_parser_set_meta_csp(DocumentParser *parser, bool enabled);
/* When author scripts are disabled, avoid materializing their potentially
   multi-megabyte raw-text payloads in the DOM. A bounded amount of JSON-LD is
   retained for semantic media and Reader discovery. */
bool document_parser_set_inert_script_policy(
    DocumentParser *parser, bool discard, size_t maximum_json_bytes,
    size_t maximum_inline_script_bytes);
/* The HTML <script> element whose text the tokenizer is reading (its end
   tag not yet fed), or NULL. */
lxb_dom_node_t *document_parser_open_script(const DocumentParser *parser);
/* The tree builder's current node (the open element the next token is
   inserted at, foster parenting aside), or NULL when no parse is running
   or no element is open yet. */
lxb_dom_node_t *document_parser_current_node(const DocumentParser *parser);
bool document_parser_script_was_truncated(
    const DocumentParser *parser, const lxb_dom_node_t *script);
/* Preserve the active HTML tree-builder model while discarding only future
   raw script payload text after navigation has shed optional author work. */
bool document_parser_discard_remaining_script_text(DocumentParser *parser);
/* The Content-Type charset of the response (tilefinch_encoding_from_content_
   type). Must precede the first feed; NONE leaves the decision to the BOM
   and the prescan. */
bool document_parser_set_transport_encoding(DocumentParser *parser,
                                            TilefinchEncoding encoding);
bool document_parser_feed(DocumentParser *parser, const char *data,
                          size_t length);
void document_parser_set_element_closed_callback(
    DocumentParser *parser, DocumentElementClosedCallback callback,
    void *opaque);
/* Installs the streaming inline-script admission check (NULL removes it).
   It is asked only for executable script text the inline-script limit has
   not already dropped. */
void document_parser_set_inline_script_admit_callback(
    DocumentParser *parser, DocumentInlineScriptAdmitCallback callback,
    void *opaque);
/* Deliver EOF to the tree builder without finalizing, so a caller can run a
   last parser mutation checkpoint over the insertions EOF performs while the
   document is still parser-owned. document_parser_finish does this itself
   when the caller has not. */
bool document_parser_end_input(DocumentParser *parser);
bool document_parser_finish(DocumentParser *parser, PocDocument *document);
void document_parser_abort(DocumentParser *parser);

/* Parser-insertion journal (see DocumentParserInsertionJournal). Arming is
   cheap and idempotent; disarming releases the journal. Clearing keeps the
   armed state and capacity for the next checkpoint. Any native destruction
   of a detached subtree must discard it from the journal first. */
void document_parser_insertions_arm(PocDocument *document, bool armed);
bool document_parser_insertions_pending(const PocDocument *document);
void document_parser_insertions_clear(PocDocument *document);
void document_parser_insertions_discard_subtree(PocDocument *document,
                                                lxb_dom_node_t *root);

/* HTML nonce attributes. An element's [[CryptographicNonce]] is its nonce
   attribute until the element is given a slot: by connecting to a document
   whose header-delivered CSP enabled hiding (the attribute then reads as
   empty), or by the nonce IDL setter. An author write to the attribute
   drops the slot again. Elements whose node->user already carries other
   native state, or past the bounded slot table, keep a visible attribute:
   hiding is a confidentiality measure, the CSP check stays correct. */
const char *document_element_nonce(lxb_dom_node_t *element, size_t *length);
bool document_element_set_nonce(PocDocument *document,
                                 lxb_dom_node_t *element, const char *value,
                                 size_t length);
/* Called once a header-delivered policy is known; hides the nonces of
   already connected elements and of every element connected later. */
bool document_nonce_hiding_enable(PocDocument *document);
/* HTML's http-equiv "Content-Security-Policy" state: appends the policy of
   every <meta http-equiv="Content-Security-Policy" content="..."> in the
   document's head (Chrome's rule: a connected descendant of document.head)
   to the document's policy. It runs where an element is inserted (the
   streaming parser after each token, the DOM bridge after an insertion),
   so a policy applies from its insertion on and never to what was already
   checked; removing the element later does not remove the policy. Unless
   `force`, the head is scanned only when some <meta> was inserted since
   the document's last scan. Returns whether the enforced policy changed
   (and then calls content_security_policy_changed). With `force` (a
   document parsed whole before its scripts run) no element counts as
   prepared before the policies. */
bool document_apply_meta_csp(PocDocument *document, bool force);
/* Called only at a parser script-close checkpoint. Remembers an eligible
   classic deferred/async request's resolved URL and current policy count.
   Refusal is fail-closed, never a reason to stop the document. */
void document_meta_csp_prepare_script(PocDocument *document,
                                      lxb_dom_node_t *node,
                                      const char *document_url);
/* Consumes the prepared record. Only that same resolved request target is
   exempt from policies added after preparation; every other target gets 0. */
uint8_t document_meta_csp_take_prepared_grant(PocDocument *document,
                                             const lxb_dom_node_t *node,
                                             const char *base_url);
/* HTML cloning steps: copy each source element's [[CryptographicNonce]]
   to its clone (after Lexbor copied attributes and the caller cleared the
   clone's native state). False when the bounded walk is exceeded. */
bool document_nonce_clone_subtree(lxb_dom_node_t *source,
                                  lxb_dom_node_t *clone, bool deep);

/* Constructed stylesheets (new CSSStyleSheet()) and adoptedStyleSheets.

   A constructed sheet's text lives in a reusable CSSOM override keyed by
   a detached <style> element the script bridge owns and pins while any list
   adopts it; this registry knows
   those elements, their text revision, and each adopting root's list (the
   document, or a shadow root's native carrier). The stylesheet builders
   parse every active sheet once, after the document's own <style> and
   <link> sources: however many roots adopt a sheet, its rules enter the
   cascade once. Tilefinch's cascade is document-wide (shadow trees are not
   style scopes), so adoption by one root or by fifty is the same cascade.

   The active tier is the adopted sheets of the document and of connected
   shadow roots: lists in the order they were first set, each list in array
   order, a sheet at its first appearance. Bounded: a list holds at most
   DOCUMENT_ADOPTED_SHEETS_PER_ROOT sheets (a shadow root's
   DOCUMENT_ADOPTED_SHEETS_PER_SHADOW), and the registry at most
   DOCUMENT_ADOPTION_ROOT_LIMIT lists, DOCUMENT_CONSTRUCTED_SHEET_LIMIT
   sheets and DOCUMENT_CONSTRUCTED_TEXT_LIMIT bytes of sheet text; a
   refused registration leaves everything as it was. */
#define DOCUMENT_ADOPTED_SHEETS_PER_ROOT 64u
/* Every component instance has a list of its own, and only the document's
   gathers a sheet for each component of the page. */
#define DOCUMENT_ADOPTED_SHEETS_PER_SHADOW 16u
/* Lit gives every component instance's shadow root its class's sheets, so
   a component page needs one list per live root (MDN: ~100; the Internet
   Archive's search results six per result tile, ~385 for 64 tiles and
   more as its infinite scroll adds them). How many roots a page attaches
   is decided by memory (js_dom_register_shadow_root); this bound equals
   the bridge's hard bound, DOM_BRIDGE_SHADOW_ROOT_LIMIT (asserted in
   js_dom_handles.c), the document's own list included. The list block
   grows with use; the sorted index is uint16_t; the registry exists only
   on pages that adopt sheets. */
#define DOCUMENT_ADOPTION_ROOT_LIMIT 2048u
#define DOCUMENT_CONSTRUCTED_SHEET_LIMIT 256u
#define DOCUMENT_CONSTRUCTED_TEXT_LIMIT (1024u * 1024u)
/* CSSOM override entries: one per <style> node a script edited. Each edit
   needs a DOM handle, so this is SCRIPT_DOM_HANDLE_SLOT_CAPACITY_MAX
   (js_runtime.h asserts they agree); an entry outlives a handle slot the
   bridge released, so the cap, not the handle table, bounds the count. */
#define DOCUMENT_CSSOM_SHEET_LIMIT 65504u
/* CSSOM edits never change DOM text. Overrides have reusable Budget-owned
   storage, one entry per edited <style> node and at most 1 MiB UTF-8 text
   per source (the bridge's 256 Ki UTF-16-unit quota). Aggregate text and
   capacity share the existing Budget ceiling; constructed sheet quotas
   remain unchanged. Author child/data edits reset even identical writes. */
bool document_cssom_sheet_set_text(PocDocument *document, lxb_dom_node_t *node,
                                   const char *text, size_t length,
                                   bool constructed, bool *active);
/* The text the cascade reads in place of the element's own: the edited
   text, "" while the sheet is disabled, or NULL when script changed
   neither. */
/* Puts `text` in the sheet's text `tail` UTF-16 units before its end, where
   the sheet is still at `revision` and has the room: adding a rule need not
   write a long sheet again. False changes nothing; set the whole text. */
bool document_cssom_sheet_insert_text(PocDocument *document,
                                      lxb_dom_node_t *node,
                                      uint32_t revision, size_t tail,
                                      const char *text, size_t length,
                                      bool constructed, bool *active);
const char *document_cssom_sheet_text(const lxb_dom_node_t *node,
                                     size_t *length);
/* The edited text itself, disabled or not; NULL when there is none. */
const char *document_cssom_sheet_edited_text(const lxb_dom_node_t *node,
                                             size_t *length);
/* StyleSheet.disabled of a <style>, <link> or constructed sheet, apart from
   a link's own `disabled` attribute. It belongs to the sheet, so replacing
   the element's text, or a link's href, starts an enabled one. False only
   when memory refuses; `*active` reports whether the cascade may change. */
bool document_cssom_sheet_disabled(const lxb_dom_node_t *node);
bool document_cssom_sheet_set_disabled(PocDocument *document,
                                       lxb_dom_node_t *node, bool disabled,
                                       bool constructed, bool *active);
/* An element inserted anew has a new sheet: enables those within `root`. */
void document_cssom_enable_subtree(PocDocument *document,
                                   const lxb_dom_node_t *root);
uint32_t document_cssom_sheet_revision(const lxb_dom_node_t *node);
void document_cssom_sheet_reset(const lxb_dom_node_t *node);
void document_cssom_discard_subtree(PocDocument *document,
                                    const lxb_dom_node_t *root);
void document_cssom_sheets_destroy(PocDocument *document);
/* Stable native-document registry routing, independent of PocDocument moves. */
struct DocumentCssomSheets *document_cssom_registry(const lxb_dom_node_t *node);
bool document_cssom_registry_attach(PocDocument *document,
                                    struct DocumentCssomSheets *registry);
void document_cssom_registry_detach(PocDocument *document,
                                    bool release_new_routing_registry);
#define DOCUMENT_ADOPTED_TIER_LIMIT 64u
/* Bytes of parsed form (structural IR plus compiled selector fragment)
   kept for all of a document's constructed sheets together, so a full
   stylesheet rebuild replays them instead of reparsing. Past it a sheet
   keeps part of its form, or none, and is reparsed. */
#define DOCUMENT_CONSTRUCTED_CACHE_LIMIT (640u * 1024u)
/* Records that `sheet` (a detached <style>) now holds `text_bytes` of text,
   registering it on first use; its revision advances. False when a bound
   refuses it (nothing changes). `active` reports whether a connected root
   adopts it, so the cascade must change. */
bool document_constructed_sheet_note_text(PocDocument *document,
                                          lxb_dom_node_t *sheet,
                                          size_t text_bytes, bool *active);
/* Whether `text_bytes` of text for `sheet` would fit the text bound. */
bool document_constructed_sheet_text_fits(const PocDocument *document,
                                          const lxb_dom_node_t *sheet,
                                          size_t text_bytes);
bool document_constructed_sheet_known(const PocDocument *document,
                                      const lxb_dom_node_t *node);
/* Replaces `root`'s list (NULL root: the document) with `sheets`, each
   already registered. An empty list keeps the root registered (see
   document_adoption_root_known). Sheets no list names
   any more are written to `released` (capacity
   DOCUMENT_ADOPTED_SHEETS_PER_ROOT) for the owner to unpin. False when a
   bound refuses the change (nothing changes). */
bool document_adoption_set(PocDocument *document, lxb_dom_node_t *root,
                           lxb_dom_node_t *const *sheets, size_t count,
                           lxb_dom_node_t **released,
                           size_t *released_count);
/* Whether any list adopts `sheet`. */
bool document_constructed_sheet_adopted(const PocDocument *document,
                                        const lxb_dom_node_t *sheet);
/* Whether a list was ever set for shadow-root carrier `root` and the
   carrier still lives: an emptied list stays registered until its
   subtree is destroyed. Compares addresses only. */
bool document_adoption_root_known(const PocDocument *document,
                                  const lxb_dom_node_t *root);
/* Whether `node` is a shadow-root carrier whose list is not empty. */
bool document_adoption_root_has_sheets(const PocDocument *document,
                                       const lxb_dom_node_t *node);
/* Whether any shadow root (not the document) adopts a sheet: a cheap
   guard before per-node document_adoption_root_has_sheets() lookups. */
bool document_adoption_shadow_roots_present(const PocDocument *document);
/* The active tier in cascade order, with each sheet's text revision
   (`revisions` may be NULL). Returns the count, or SIZE_MAX when it does
   not fit `capacity`. */
size_t document_adopted_sheets_active(const PocDocument *document,
                                      lxb_dom_node_t **sheets,
                                      uint32_t *revisions, size_t capacity);
/* The document_adopted_tier_hash fold of one tier entry. The page sheet
   keeps the fold of the entries it parsed (Stylesheet). */
uint64_t document_adopted_tier_hash(uint64_t hash,
                                    const lxb_dom_node_t *sheet,
                                    uint32_t revision);
/* Identity of everything adoption contributes to the cascade: each active
   list's root and sheets with their text revisions, in order. 0 when no
   list is active. */
uint64_t document_adopted_sheets_signature(const PocDocument *document);
/* Before `root`'s subtree is destroyed: forgets the lists of roots inside
   it and the sheets inside it. Sheets no list names any more are written to
   `released` (up to `capacity`; the count is returned) for unpinning. */
size_t document_adoptions_discard_subtree(PocDocument *document,
                                          const lxb_dom_node_t *root,
                                          lxb_dom_node_t **released,
                                          size_t capacity);
/* The adoption lists in cascade order, for scoping: the index-th list's
   root (NULL: the document), sheets and whether it is active (the document,
   or a connected shadow root). Copies at most DOCUMENT_ADOPTED_SHEETS_PER_ROOT
   pointers into the caller's sheets array. False past the last list. */
bool document_adoption_list_at(const PocDocument *document, size_t index,
                               const lxb_dom_node_t **root,
                               lxb_dom_node_t **sheets, size_t *count,
                               bool *active);
/* The parsed form cached for `sheet` at text `revision`: borrowed, valid
   until the next registry change. False when there is none. */
bool document_constructed_sheet_cache(const PocDocument *document,
                                      const lxb_dom_node_t *sheet,
                                      uint32_t revision,
                                      const unsigned char **ir,
                                      size_t *ir_bytes,
                                      const unsigned char **fragment,
                                      size_t *fragment_bytes);
/* Copies a freshly built parsed form for `sheet` at `revision` into the
   registry (document-owned, charged to style), replacing any older one;
   within the cache bound, the IR first. A text change drops it. False
   when nothing was kept. A cache, not document content: stylesheet
   builders holding a const document may fill it. */
bool document_constructed_sheet_cache_store(const PocDocument *document,
                                            const lxb_dom_node_t *sheet,
                                            uint32_t revision,
                                            const unsigned char *ir,
                                            size_t ir_bytes,
                                            const unsigned char *fragment,
                                            size_t fragment_bytes);
/* Counts a parse of `sheet`'s text at `revision`; true from the second
   parse on, when caching its parsed form starts to pay. */
bool document_constructed_sheet_note_parse(const PocDocument *document,
                                           const lxb_dom_node_t *sheet,
                                           uint32_t revision);
/* The text revision of a registered constructed sheet; false when `sheet`
   is not registered. */
bool document_constructed_sheet_revision(const PocDocument *document,
                                         const lxb_dom_node_t *sheet,
                                         uint32_t *revision);
size_t document_constructed_sheet_cache_bytes(const PocDocument *document);
/* Registered constructed sheets (diagnostics and tests). */
size_t document_constructed_sheet_count(const PocDocument *document);
void document_adopted_sheets_destroy(PocDocument *document);

/* Scope raw Lexbor mutations to the document that owns the resulting DOM
   allocations. Callers which mutate parser.document outside parser APIs must
   use this pair; normal script/controller paths scope this automatically. */
BudgetAllocationOwner document_allocation_owner_enter(
    const PocDocument *document);
void document_allocation_owner_leave(const PocDocument *document,
                                     BudgetAllocationOwner previous_owner);

/* Host-side style inputs.
 *
 * Script DOM writes reach style caches as the bridge's mutation notes. Every
 * other DOM change (parser, controller, reader mode, native media cards, ...)
 * advances this process-wide generation instead: page documents route their
 * Lexbor insertion, removal and attribute callbacks through it, parser input
 * advances it per fed chunk, and a host input that changes computed style
 * without touching the DOM calls document_style_changed() directly. Caches
 * that outlive one script entry key on it. Monotonic; only equality means
 * "nothing changed". */
uint64_t document_style_generation(void);
void document_style_changed(void);
/* True while no <iframe> or <frame> can be in any of `document`'s trees
   (connected, detached or template contents): every element is inserted
   somewhere when created, and page documents count frame-container
   insertions process-wide, so none has been inserted anywhere since the
   document's parse began. A document whose insertions are not counted
   answers false. Lets frame walks skip pages without frames. */
bool document_frames_impossible(const PocDocument *document);
/* Cached presence test for the optional image fallback; notices insertions
   after parse without walking an unchanged page when scrolling. */
bool document_may_have_noscript(PocDocument *document);
/* Lexbor writes between these do not advance the generation: the script
   bridge journals its own writes as mutation notes, and a probe that
   restores what it changed leaves nothing to see. Nesting is allowed. An
   unbracketed write is still correct, only conservative. */
void document_style_quiet_begin(void);
void document_style_quiet_end(void);
/* Called for every node Lexbor removes from its parent, including each node
   of a subtree being destroyed, whatever the cause. A style cache keyed by
   node address evicts the node here, before the address can be reused.
   Bounded: registration fails when every slot is taken. */
typedef void (*DocumentNodeRemovalListener)(void *opaque,
                                            const lxb_dom_node_t *node);
bool document_node_removal_listen(DocumentNodeRemovalListener listener,
                                  void *opaque);
void document_node_removal_unlisten(DocumentNodeRemovalListener listener,
                                    void *opaque);

bool document_parse(PocDocument *document, Budget *budget,
                    const char *html, size_t html_length, size_t chunk_size);
/* document_parse with the response's Content-Type charset (see
   document_parser_set_transport_encoding). */
bool document_parse_with_transport_encoding(
    PocDocument *document, Budget *budget, const char *html,
    size_t html_length, size_t chunk_size, TilefinchEncoding transport);
bool document_refresh(PocDocument *document);
/* Native rollback restored body text; the title did not change. Recount
   without allocating a new title when there may be no spare memory. */
bool document_refresh_restored_text(PocDocument *document);
/* When a bounded script pass cannot start authored client-side UI, preserve
   useful static content: materialize a server-authored header navigation or
   replace a loading-only metadata-rich body with a small summary. Returns
   true only when it changed the connected document.
   Each replacement of author children goes through `replace` when given:
   a live script realm can still hold wrappers into those children, and only
   its bridge may decide when they die (see
   script_runtime_replace_element_inner_html). Without `replace` the old
   children are destroyed at once, which is correct only when no realm can
   reference them. */
bool document_install_static_shell_fallback(
    PocDocument *document, DocumentInnerHtmlReplaceCallback replace,
    void *replace_opaque);
void document_note_connected_mutation(PocDocument *document);
/* A connected attribute value changed (setAttribute, removeAttribute, an
   inline style write). No count, text or title statistic can change, so
   callers need not refresh the document: this folds the name's presence
   flags in conservatively and marks the attribute totals stale. */
void document_note_attribute_mutation(PocDocument *document,
                                      const char *name, size_t length);
/* Check before overwriting the old bytes. After the write, false from
   document_note_text_mutation requests the normal batched stats refresh. */
bool document_text_change_is_ascii(lxb_dom_node_t *node,
                                   const char *text, size_t length);
bool document_note_text_mutation(PocDocument *document,
                                 const lxb_dom_node_t *node,
                                 size_t old_length, size_t new_length,
                                 bool ascii_change);
/* Recompute attribute_count/attribute_value_bytes if they are stale. */
void document_refresh_attribute_totals(PocDocument *document);
/* Lexbor's document-owned fragment parser is not reentrant with an active
   streaming parse.  This wrapper preserves the streaming parser while
   applying a synchronous element innerHTML mutation. It destroys the old
   children outright, so it is only for elements no script realm can have
   wrapped (fresh native elements, or documents without a realm). */
bool document_set_element_inner_html(PocDocument *document,
                                     lxb_dom_node_t *element,
                                     const char *html, size_t length);
/* Parses `markup` as a fragment in the context of `after`'s parent element
   and inserts it right after `after`, counting a parser write. The scripts
   in it stay unstarted. False, with nothing inserted, when `after` has no
   parent element or the parse fails. */
bool document_insert_markup_after(PocDocument *document,
                                  lxb_dom_node_t *after,
                                  const char *markup, size_t length);
/* Retain one complete, bounded server-rendered body across author-script
   execution. A partial serialization is never exposed as a fallback. */
bool document_body_snapshot_capture(PocDocument *document,
                                    DocumentBodySnapshot *snapshot);
/* The same bounded body with its <script> elements left out: what a page
   whose realm has been retired can still show (memory rescue). */
bool document_body_snapshot_capture_without_scripts(
    PocDocument *document, DocumentBodySnapshot *snapshot);
/* The server text and actions under <body>, outside script, style,
   template, svg and noscript: what a reader sees before author script has
   built anything. One allocation-free walk of at most node_limit nodes
   (truncated when it stopped there) serves every "does the server page
   have content" question: heavy pages, the body snapshot and memory
   rescue. Each caller keeps its own threshold. */
typedef struct {
    /* Non-space text bytes, and text bytes with each whitespace run
       counted once. */
    size_t text_bytes;
    size_t collapsed_text_bytes;
    /* Links with an href, buttons, inputs, selects, textareas and forms. */
    size_t action_count;
    bool truncated;
} DocumentVisibleContent;
#define DOCUMENT_SNAPSHOT_VISIT_LIMIT 4096u
DocumentVisibleContent document_body_visible_content(
    const PocDocument *document, size_t node_limit);
/* Allocation-free, 4K-node-bounded census used to detect a compact late
   server action without serializing the body at every parser checkpoint. */
size_t document_body_action_count(const PocDocument *document);
/* A replacement callback owns external-handle retirement and mutation
   publication; the callback-free path performs the native equivalents. */
bool document_body_snapshot_restore_if_degraded(
    PocDocument *document, const DocumentBodySnapshot *snapshot,
    DocumentBodySnapshotReplaceCallback replace, void *replace_opaque);
void document_body_snapshot_destroy(DocumentBodySnapshot *snapshot);
/* Materializes the legacy aggregate body-text view on first use. The live DOM
   remains authoritative and document_refresh invalidates this derived cache. */
const char *document_body_text(PocDocument *document);
void document_destroy(PocDocument *document);
lxb_dom_node_t *document_body_node(const PocDocument *document);
/* The live <head>: the first HEAD child of the root element, or NULL. Never
   lexbor's cached head pointer, which can outlive the head it names. */
lxb_dom_node_t *document_head_node(const PocDocument *document);
const char *document_element_name(lxb_dom_node_t *node, size_t *length);
/* Whether `node` is an element named exactly `wanted` (lower-case for HTML
   elements), or named `wanted` up to ASCII case. */
bool document_element_name_is(lxb_dom_node_t *node, const char *wanted);
bool document_element_name_is_ignoring_case(lxb_dom_node_t *node,
                                            const char *wanted);
/* Nearest shared ancestor, including the nodes themselves, or NULL. */
lxb_dom_node_t *document_common_ancestor(lxb_dom_node_t *left,
                                         lxb_dom_node_t *right);
/* An attribute's value, or NULL when the element has no such attribute.
   A valueless attribute (<script crossorigin>) has the empty value "", as
   the DOM defines it: lexbor stores no value for one, and treating that as
   absent would make every boolean and enumerated attribute written without
   a value read as missing. */
const char *document_attribute(lxb_dom_node_t *node, const char *name,
                               size_t *length);
/* The element's crossorigin CORS settings attribute state. */
TilefinchCorsSettings document_cors_settings(lxb_dom_node_t *node);
/* An HTML <meta http-equiv=refresh> (ASCII case-insensitive). */
bool document_is_refresh_meta(lxb_dom_node_t *node);
/* The one rule for a page's preview image: a <meta> whose property (or,
   when that is absent or empty, name) is og:image, og:image:secure_url or
   twitter:image, ASCII case-insensitive. Returns its content and length,
   or NULL. Each caller applies its own scheme and length limits. */
const char *document_meta_image_content(lxb_dom_node_t *node, size_t *length);
/* CSP distinguishes authored/setAttribute style text from declarations made
   through the CSSOM. Lexbor attribute nodes provide a stable, clone-safe
   provenance slot without adding a page-sized side table. */
bool document_style_attribute_cssom_authorized(lxb_dom_node_t *node);
void document_style_attribute_set_cssom_authorized(lxb_dom_node_t *node,
                                                    bool authorized);
/* Shadow-root carriers: the display:contents element the script bridge
   appends to a shadow host to hold its shadow tree. Only native code can
   mark one. Layout walks the flat tree (document_flat_first_child below);
   a light child the flat tree leaves out (no slot is assigned it, or its
   slot does not render because it or a shadow ancestor is `hidden`) is
   also resolved display:none, so no path gives it a box. */
bool document_mark_shadow_carrier(lxb_dom_node_t *node);
/* What a <template shadowrootmode> says about its root. */
enum {
    DOCUMENT_DECLARED_SHADOW_CLOSED = 1,
    DOCUMENT_DECLARED_SHADOW_DELEGATES_FOCUS = 2,
    DOCUMENT_DECLARED_SHADOW_CLONABLE = 4
};
typedef struct DocumentDeclaredShadowRoot {
    lxb_dom_node_t *carrier;
    unsigned flags;
} DocumentDeclaredShadowRoot;
/* Nodes one walk of a document visits; a refresh fails past it. */
#define DOCUMENT_TRAVERSAL_NODE_LIMIT 65536u
/* The bound of a walk up the tree: it only ends a walk around a cycle. */
#define DOCUMENT_ANCESTOR_LIMIT 4096u
/* Whether `parsed`'s children, from `length` bytes of markup, may replace
   `parent`'s without taking the document past that limit. */
bool document_admit_markup(PocDocument *document, const lxb_dom_node_t *parent,
                           bool connected, const lxb_dom_node_t *parsed,
                           size_t length, size_t *nodes);
/* Manual slot assignment (slot.assign()): nodes per call, slots with an
   assignment per document, and assigned nodes per document. */
#define DOCUMENT_MANUAL_SLOT_LIST_LIMIT 1024u
#define DOCUMENT_MANUAL_SLOT_LIMIT 128u
#define DOCUMENT_MANUAL_SLOT_NODE_LIMIT 4096u
bool document_mark_manual_shadow_carrier(PocDocument *document,
                                         lxb_dom_node_t *node);
bool document_shadow_assign_manually(PocDocument *document, lxb_dom_node_t *slot,
                                     lxb_dom_node_t *const *nodes, size_t count);
#if !defined(__PSP__)
/* Children visited looking for carriers since the process started. */
size_t document_test_shadow_scan_visits(void);
/* Attributes examined while identifying native carriers. */
size_t document_test_shadow_attribute_visits(void);
/* Attribute lookups that went through lexbor's name table. */
size_t document_test_attribute_table_lookups(void);
#endif
bool document_node_is_shadow_carrier(const lxb_dom_node_t *node);
/* Scripts cannot remove a carrier's native identity attribute. An author
   attribute with the same name is ordinary; native teardown stays free to
   destroy the carrier and its attributes directly. */
bool document_shadow_attribute_protected(const lxb_dom_node_t *node,
                                          const char *name, size_t length);
lxb_dom_node_t *document_shadow_carrier_of_host(const lxb_dom_node_t *host);
/* The nearest carrier at or above `node` (bounded walk), or NULL. */
lxb_dom_node_t *document_shadow_carrier_containing(
    const lxb_dom_node_t *node);
bool document_shadow_light_child_rendered(const lxb_dom_node_t *carrier,
                                          lxb_dom_node_t *child);
bool document_manual_shadow_excludes(const lxb_dom_node_t *node);
/* False for a host's light text child the flat tree leaves out. */
bool document_shadow_text_rendered(lxb_dom_node_t *text);
/* Flat-tree traversal (DOM 4.2.2.3 / CSS Scoping 2): a shadow host's
   children are its shadow tree (the carrier), a slot's are its assigned
   light nodes (else its fallback content), and a light child's parent is
   its slot. Plain DOM order on pages without shadow trees. Layout walks
   boxes in this order, so slotted content lays out at its slot. */
bool document_shadow_trees_present(void);
lxb_dom_node_t *document_flat_first_child(lxb_dom_node_t *node);
lxb_dom_node_t *document_flat_next_sibling(lxb_dom_node_t *node);
lxb_dom_node_t *document_flat_parent(lxb_dom_node_t *node);
/* The <summary> that labels a <details>: its first. NULL for none. */
lxb_dom_node_t *document_details_summary(const lxb_dom_node_t *details);
/* Text directly in a closed <details> is not shown (its elements get
   display:none). */
bool document_text_in_closed_details(const lxb_dom_node_t *text);
/* The slot that `node`, or the nearest light ancestor of it that has one, is
   assigned to; NULL outside slotted content. */
lxb_dom_node_t *document_flat_slot_above(lxb_dom_node_t *node);
/* document_node_within, and through slots as well: whether `node`'s box is
   generated inside `ancestor`'s. */
bool document_flat_node_within(const lxb_dom_node_t *node,
                               const lxb_dom_node_t *ancestor);
/* Explicit inertness follows the flat tree; an active modal dialog escapes
   ancestor inertness but not its own inert attribute. Bounded, no allocation. */
bool document_node_is_inert(lxb_dom_node_t *node);
/* The number a tabindex attribute gives, false without a valid one. */
bool document_tabindex(const lxb_dom_node_t *node, int *value);
/* Place of an open modal dialog among those shown (showModal numbers them
   as it opens them), at least 1; 0 for any other node. */
unsigned document_modal_order(const lxb_dom_node_t *node);
const char *document_control_value(lxb_dom_node_t *node, size_t *length);
/* The text an input or textarea holds: its live value, or the authored one
   (a textarea's first text) until that changes. */
const char *document_control_text(lxb_dom_node_t *node, size_t *length);
/* True only when a live text value differs from its captured default. */
bool document_control_value_changed(lxb_dom_node_t *node);
/* Text entry, a native control default the user pressed and a restored
   history draft mark the value as the user's; a page script's assignment,
   or Back restoring one, does not. A user draft is a marked value that
   differs from its default: what leaving the page would lose. */
void document_control_mark_user_edit(lxb_dom_node_t *node);
bool document_control_user_draft(lxb_dom_node_t *node);
bool document_control_value_set(PocDocument *document, lxb_dom_node_t *node,
                                const char *value, size_t length);
/* Script holds a value that document_control_value_set could not copy. The
   text drawn is an older one, so an edit must not build on it. */
/* Drops a field's own value, so that its markup says it again. */
bool document_control_value_forget(PocDocument *document, lxb_dom_node_t *node);
void document_control_value_refuse(PocDocument *document,
                                   lxb_dom_node_t *node);
/* What validation knows of a control beyond its attributes: script reports
   a failure (a message of its own, text its type cannot read), and the user
   or a submission has touched it (:user-valid, :user-invalid). */
#define DOCUMENT_CONTROL_INVALID 1u
#define DOCUMENT_CONTROL_TOUCHED 2u
#define DOCUMENT_CONTROL_HAS_FILES 4u
unsigned document_control_validity(const lxb_dom_node_t *node);
/* Whether that changed anything. */
bool document_control_validity_set(PocDocument *document, lxb_dom_node_t *node,
                                   unsigned flag, bool on);
bool document_control_value_refused(const PocDocument *document,
                                    lxb_dom_node_t *node);
bool document_control_value_snapshot(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlValueSnapshot *snapshot);
/* Replaces the live value while retaining the prior allocation in snapshot.
   Finish with commit on successful presentation or restore on failure. */
bool document_control_value_transaction_set(
    PocDocument *document, lxb_dom_node_t *node,
    const char *value, size_t length,
    DocumentControlValueSnapshot *snapshot);
void document_control_value_commit(
    PocDocument *document, DocumentControlValueSnapshot *snapshot);
/* Restores without allocating. It also removes a control-state record which
   the failed edit created for a node that previously had none. */
bool document_control_value_restore(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlValueSnapshot *snapshot);
bool document_control_checked_snapshot(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlCheckedSnapshot *snapshot);
bool document_control_checked_restore(
    PocDocument *document, lxb_dom_node_t *node,
    const DocumentControlCheckedSnapshot *snapshot);
/* Returns the bounded authored value captured before the live input/textarea
   value first changes. Reset defaults remain page-owned and survive later
   editing without being stored in author-visible data attributes. */
bool document_control_default_value(
    PocDocument *document, lxb_dom_node_t *node,
    const char **value, size_t *length);
/* Checked state is -1 when it follows the authored attribute, otherwise
   bit 0 is live checkedness and bit 1 is the dirty checkedness flag. */
int document_control_checked_state(lxb_dom_node_t *node);
bool document_control_checked(lxb_dom_node_t *node);
bool document_option_selected(lxb_dom_node_t *option);
bool document_option_enabled(lxb_dom_node_t *option);
/* A select that shows several options at once instead of a menu. */
bool document_select_list_box(lxb_dom_node_t *select);
lxb_dom_node_t *document_default_option(lxb_dom_node_t *select);
lxb_dom_node_t *document_selected_option(lxb_dom_node_t *select);
bool document_control_checked_set(
    PocDocument *document, lxb_dom_node_t *node, int checked_state);
bool document_control_resize_set(PocDocument *document, lxb_dom_node_t *node,
                                 int width, int height);
bool document_control_resize(lxb_dom_node_t *node,
                             int *width, int *height);
/* Returns the parser-established form owner retained for native controls
   whose malformed-table recovery moved them outside their source form.
   Explicit form= and later DOM association rules remain the caller's
   responsibility. */
lxb_dom_node_t *document_control_parser_form_owner(lxb_dom_node_t *node);
bool document_has_parser_form_owners(const PocDocument *document);
/* Detach engine-owned live control values before Lexbor destroys a subtree.
   This prevents node->user and the document registry from retaining pointers
   to one another after script-driven detached-node reclamation. */
bool document_control_state_discard_subtree(
    PocDocument *document, lxb_dom_node_t *root);
const char *document_text_data(lxb_dom_node_t *node, size_t *length);
/* Returns the calculated document base URL. The first connected base element
   with an href attribute is authoritative, including an empty or invalid
   href, and freezes its resolved URL until that first element or exact href
   changes. A failed resolution freezes the then-current document fallback
   rather than consulting a later base element. */
bool document_base_url(PocDocument *document, const char *document_url,
                       char *output, size_t output_size);
/* Computes the document's normalized Referrer-Policy from a normalized or
   mixed-case response fallback and any valid <meta name=referrer> override.
   Invalid metadata is ignored. Traversal is nonrecursive and bounded. */
bool document_referrer_policy(const PocDocument *document,
                              const char *response_fallback,
                              char *output, size_t output_size);
bool document_mobile_viewport(const PocDocument *document, int device_width,
                              int legacy_width, MobileViewport *viewport);
/* Returns the first connected manifest link's borrowed href. Callers resolve
   it against document_base_url before any network or storage operation. */
const char *document_web_app_manifest_href(
    const PocDocument *document, size_t *length);

/* Memory-study diagnostics (TILEFINCH_MEMORY_DIAGNOSTICS builds): the
   make-up of one document's DOM, by a bounded walk at report time. Arena
   figures are Budget charges (headers included); "used" is the bytes the
   arena handed out, freed blocks it keeps for reuse included. */
typedef struct {
    size_t node_arena_chunks, node_arena_bytes, node_arena_used;
    size_t text_arena_chunks, text_arena_bytes, text_arena_used;
    size_t hash_bytes;
    size_t script_text_bytes, script_text_nodes, script_text_largest;
    size_t style_text_bytes, style_text_nodes, style_text_largest;
    size_t other_text_bytes, comment_bytes;
    size_t attribute_value_bytes;
    size_t elements, text_nodes, attributes, nodes;
    size_t tokenizer_capacity;
    /* Lexbor's own objects outside the arenas: the document object, the
       parser, tokenizer (its buffer, token pools and scratch arena) and
       tree builder with their stacks, as Budget charges. */
    size_t lexbor_object_bytes;
    /* The extracted body text and Tilefinch's per-document side tables
       (title, control states, nonce registry, adopted/CSSOM sheets,
       registered properties, declared-video and media JSON caches, base
       URL snapshots) charged DOM. */
    size_t body_text_bytes;
    size_t side_table_bytes;
    bool truncated;
} DocumentMemorySplit;
bool document_memory_split(const PocDocument *document,
                           DocumentMemorySplit *split);
/* Largest tokenizer buffer any parse held between input windows. */
size_t document_tokenizer_high_water(void);

#endif
