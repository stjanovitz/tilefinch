#ifndef TILEFINCH_PAGE_SNAPSHOT_H
#define TILEFINCH_PAGE_SNAPSHOT_H

#include "tilefinch/embed.h"

/*
 * Stable read-only frontend view. Strings and geometry are copied so a UI
 * never retains engine-owned pointers across a navigation commit.
 */
typedef struct {
    char url[TILEFINCH_URL_CAPACITY];
    char title[256];
    bool secure;
    bool can_go_back;
    bool can_go_forward;
    bool has_focus;
    bool focus_has_authored_outline;
    bool focus_is_link;
    /* Explicit accessible name/title, never form contents or a DOM pointer. */
    char focus_label[64];
    uint32_t focus_serial;
    bool loading;
    bool basic_view;
    int scroll_y;
    int maximum_scroll_y;
    int focus_x;
    int focus_y;
    int focus_width;
    int focus_height;
    long tls_verify_result;
    bool tls_verify_result_available;
    bool tls_verification_failed;
    char tls_version[16];
    char tls_peer_issuer[96];
    uint64_t navigation_generation;
} TilefinchPageSnapshot;

typedef struct {
    char url[TILEFINCH_URL_CAPACITY], title[256];
} TilefinchEntryText;

/* A comparison token, not a DOM or pixel pointer. Resolve again before
 * running an action. Never dereference the opaque identity. */
typedef struct {
    uint64_t document, source;
    uintptr_t identity;
    size_t index;
    TilefinchTargetKind kind;
} TilefinchContextTarget;
typedef struct {
    uint64_t document;
    size_t indices[64];
    unsigned index, count;
} TilefinchImageGallery;

#define FEED_VIEW_CHOICES 6u
#define FEED_VIEW_LABEL 48u
typedef struct {
    size_t count;
    bool listing;
    char label[FEED_VIEW_CHOICES][FEED_VIEW_LABEL];
} FeedChoices;

#define PAGE_OUTLINE_LIMIT 128u

typedef struct {
    char text[72];
    int y;
    uint32_t ordinal;
    uint8_t level;
} PageHeading;

/* A snapshot, never a borrowed DOM node. Only count rows are allocated. */
typedef struct {
    unsigned count, current;
    bool partial;
    PageHeading rows[];
} PageOutline;

typedef struct {
    const PageOutline *outline;
    const PageOutline *history;
    uint64_t history_signature;
    const FeedChoices *feeds;
} PageToolsView;
#endif
