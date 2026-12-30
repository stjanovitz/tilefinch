#ifndef TILEFINCH_HOST_SCOPE_H
#define TILEFINCH_HOST_SCOPE_H

#include <stdatomic.h>

#include "tilefinch/budget.h"
#include "tilefinch/host.h"
#include "tilefinch/platform.h"
#include "tilefinch/url.h"

/* Host only. The embedding interface is single-threaded and non-reentrant.
   Select an owner at an API boundary, never inside a worker callback. The
   default scope keeps the standalone lab's exclusive-owner contract. */
typedef struct {
    bool google_fallback_active;
    bool google_refusal_note;
    char google_fallback[TILEFINCH_URL_SERIALIZED_LIMIT];
} TilefinchSiteIdentityState;

typedef struct {
    struct BrowserEngine *engine;
    unsigned media_preferences;
    Budget *parser;
    size_t parser_allocations;
    Budget *transport;
    size_t transport_users;
    void *share;
    TilefinchPlatformServices services;
    TilefinchSiteIdentityState site_identity;
    atomic_bool image_decode_pending;
    void *image_decode_worker;
    size_t image_decode_peak_bytes;
    TilefinchHttpTransport http;
    void *user;
    TilefinchStorage storage;
    Budget *storage_budget;
} TilefinchHostScope;

extern TilefinchHostScope *tilefinch_host_scope;
void tilefinch_host_select(TilefinchHostScope *scope);
void image_decode_host_scope_release(TilefinchHostScope *scope);
#endif
