/* The fetch transport's validation probes (src/tf_probe.h). The bodies
   are in fetch_probes.c, which only PSP validation builds compile. Probes
   that read the scheduler's private records are in a seam of
   scheduler.inc instead. */
#ifndef TILEFINCH_FETCH_PROBES_H
#define TILEFINCH_FETCH_PROBES_H

#include "tf_probe.h"
#include "tilefinch/fetch.h"

/* Load timeline: the response writer saw its header block, and a body
   callback arrived with `accounted` bytes already taken. */
void tf_probe_fetch_stream_headers(const void *writer);
void tf_probe_fetch_stream_body(const void *writer, size_t accounted,
                                size_t length);

/* The TLS session store was flushed. */
void tf_probe_fetch_tls_session_flush(bool live_share, size_t exported,
                                      bool dirty);

/* The libcurl share could not carry DNS and TLS sessions, or connections. */
void tf_probe_fetch_curl_share_disabled(int dns_share, int tls_share);
void tf_probe_fetch_curl_connect_share(int connection_share);

/* One curl_multi_perform or curl_multi_poll of the transport (each goes
   through fetch_multi_perform or fetch_multi_poll in fetch_internal.h). The browser's transport probe
   (src/psp_transport_probe.c) times the call and the primitives under it;
   `window` tells the end whether this call opened the probe's window. */
void tf_probe_fetch_multi_begin(bool *window);
void tf_probe_fetch_multi_end(bool window, bool poll);

/* A preconnect changed state. */
void tf_probe_fetch_preconnect(const char *event, const char *origin,
                               const FetchPreconnectCounters *counters);

#endif
