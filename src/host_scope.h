#ifndef TILEFINCH_HOST_SCOPE_H
#define TILEFINCH_HOST_SCOPE_H

#include "tilefinch/budget.h"
#include "tilefinch/host.h"

/* Host only. The embedding interface is single-threaded and non-reentrant.
   Select an owner at an API boundary, never inside a worker callback. The
   default scope keeps the standalone lab's exclusive-owner contract. */
enum { TILEFINCH_HOST_CONTEXTS = 2 };
typedef struct {
    struct BrowserEngine *engine;
    Budget *parser;
    size_t parser_allocations;
    Budget *transport;
    size_t transport_users;
    void *share;
    unsigned slot;
    TilefinchHttpTransport http;
    void *user;
    TilefinchStorage storage;
    Budget *storage_budget;
} TilefinchHostScope;

extern TilefinchHostScope *tilefinch_host_scope;
void tilefinch_host_select(TilefinchHostScope *scope);
#endif
