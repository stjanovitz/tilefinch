#ifndef TILEFINCH_READER_MODE_H
#define TILEFINCH_READER_MODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/document.h"
#include "tilefinch/style.h"

typedef enum {
    READER_PAGE_RAW = 0,
    READER_PAGE_ARTICLE,
    READER_PAGE_LISTING,
    READER_PAGE_WATCH,
    /* A bounded, action-preserving extraction of the complete visible body.
       Unlike Reader's article/listing classifier, Basic view may retain
       explicitly authored GET/search forms. */
    READER_PAGE_BASIC
} ReaderPageKind;

typedef struct {
    ReaderPageKind kind;
    uint32_t visited_nodes;
    uint32_t visible_text_bytes;
    uint32_t extracted_bytes;
    uint16_t listing_entries;
    uint16_t extracted_nodes;
    uint16_t retained_forms;
    /* Basic only: visible form controls (inputs other than hidden ones,
       selects and text areas) the view leaves out, such as those of a POST
       form or of one whose action Basic view cannot keep. */
    uint16_t dropped_controls;
    uint16_t mapped_anchors;
    bool high_confidence;
    bool prepared;
    bool bounded_out;
    bool extraction_truncated;
    /* browser_engine_prepare_basic_view stopped the page's scripts to
       make room for this view (its reclaim); never stored. */
    bool scripts_stopped;
    /* Basic kept only a little text and no form after script failure. */
    bool script_shell;
} ReaderDocumentAnalysis;

/* The floor of an extracted view's bounds (Reader and Basic, see
   reader_mode.c): every preparation may emit at least this many nodes and
   markup bytes, however little memory is left; free memory raises both. */
#define READER_EXTRACT_NODE_FLOOR 512u
#define READER_EXTRACT_BYTE_FLOOR (256u * 1024u)
#define READER_EXTRACTED_ANCHOR_PREFIX "tilefinch-extracted-"
#define READER_BASIC_MAIN_FRAGMENT "tilefinch-basic-main"
#define READER_BASIC_MAIN_MARKER "data-tilefinch-basic-main"
#define READER_BASIC_SKIP_MARKER "data-tilefinch-basic-skip"
/* The node bound a preparation started now would get from BUDGET's free
   room: from the floor up to its 8,192-node ceiling. */
#define READER_EXTRACT_NODE_CEILING_PUBLIC 8192u
size_t reader_extract_node_bound(const Budget *budget);

/* Analyze one loaded DOM and install one hidden, bounded semantic Reader tree
   in a single operation. The raw DOM remains intact; the generic Reader
   stylesheet switches which tree is presented. The caller keeps the result
   beside the page and does not repeat this work while scrolling.

   The browser supplies its already-built stylesheet, so authored
   display/visibility rules participate in primary-media admission, and
   optionally the settled source layout: it calls
   reader_document_prepare_with_layout, _complete_with_layout,
   _complete_with_stylesheet and _detached_with_stylesheet, and the Basic
   view's _basic_complete_with_layout. A NULL stylesheet keeps the
   markup-only fallback. Settled source sizing is checked against the
   source revisions; it prevents small header images expanding when wrappers
   are flattened. */
struct LayoutDocument;
bool reader_document_prepare_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const struct LayoutDocument *layout, ReaderDocumentAnalysis *analysis);
bool reader_document_prepare_complete_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const struct LayoutDocument *layout, ReaderDocumentAnalysis *analysis);
/* Commit-time recovery keeps the native extracted tree private until author
   work has settled. The returned root is detached, document-owned, and must
   be connected or discarded through the exact-root helpers below. */
bool reader_document_prepare_detached_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis, lxb_dom_node_t **prepared_root);
bool reader_document_connect_prepared_view(
    PocDocument *document, lxb_dom_node_t *root, ReaderPageKind kind);
void reader_document_discard_exact_prepared_view(
    PocDocument *document, lxb_dom_node_t *root, ReaderPageKind kind);
/* Analyze and extract into temporary bounded storage without mutating the
   document. Frontends use this to decide whether automatic Reader admission
   is warranted before consuming the document's one extracted-view slot. */
bool reader_document_analyze_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis);
/* Blank-page recovery has a stricter admission boundary than manual Reader.
   Analyze and report the content shape, but install no marker or extracted
   tree unless the complete source and extraction fit their bounds. A declined
   bounded/truncated result leaves the authored DOM transactionally intact. */
bool reader_document_prepare_complete_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis);

/* Build the separately bounded Basic view from the visible authored body.
   The source subtree remains connected and authoritative. Only explicit,
   labeled GET forms are interactive; POST forms and unowned/inert buttons
   are flattened to non-actionable content. The complete variant builds the
   entire candidate in temporary storage and installs nothing when any
   structural/byte/form bound is reached. */
/* Optional settled source geometry keeps small CSS-sized images from
   expanding to their intrinsic size when layout wrappers are flattened.
   The caller must not supply a layout with unpublished DOM mutations. */
bool reader_document_prepare_basic_complete_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const struct LayoutDocument *layout, ReaderDocumentAnalysis *analysis);
/* Same admission, except a shortened candidate returns analysis only. Its
   caller can reclaim script memory and retry without invalidating layout
   geometry or publishing a temporary DOM subtree. */
bool reader_document_prepare_basic_for_reclaim(
    PocDocument *document, const Stylesheet *stylesheet,
    const struct LayoutDocument *layout, ReaderDocumentAnalysis *analysis);

#ifndef __PSP__
/* Host test shorthands for the entry points above, without a source layout
   (and, for the first, without a stylesheet). The browser does not use
   them. */
bool reader_document_prepare(PocDocument *document,
                             ReaderDocumentAnalysis *analysis);
bool reader_document_prepare_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis);
/* The non-complete Basic view, which may install a shortened view. */
bool reader_document_prepare_basic_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis);
bool reader_document_prepare_basic_complete_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis);
#endif

/* Remove the exact native extracted root most recently appended for `kind`
   and its body marker. This is the allocation-failure rollback used when the
   BrowserEngine cannot retain provenance for an otherwise prepared view. */
bool reader_document_discard_prepared_view(
    PocDocument *document, ReaderPageKind kind);

const char *reader_page_kind_name(ReaderPageKind kind);

#endif
