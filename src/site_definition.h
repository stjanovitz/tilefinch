#ifndef TILEFINCH_SITE_DEFINITION_H
#define TILEFINCH_SITE_DEFINITION_H
#include "tilefinch/site_adapter.h"

typedef struct SiteAdapterDefinition SiteAdapterDefinition;

typedef void *(*SiteAdapterBeginCallback)(
    Budget *budget, BrowserSession *session, const char *url,
    const SiteAdapterPreferences *preferences,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size);
typedef SiteAdapterLoadStatus (*SiteAdapterPumpCallback)(
    void *implementation, const FetchPumpQuota *quota);
typedef SiteAdapterLoadStatus (*SiteAdapterStatusCallback)(
    const void *implementation);
typedef void (*SiteAdapterCancelCallback)(
    void *implementation, const char *reason);
typedef bool (*SiteAdapterTakeCallback)(
    void *implementation, SiteAdapterDocument *document);
typedef bool (*SiteAdapterMetricsCallback)(
    const void *implementation, SiteAdapterLoadMetrics *metrics);
typedef const char *(*SiteAdapterErrorCallback)(const void *implementation);
typedef void (*SiteAdapterDestroyCallback)(void *implementation);

struct SiteAdapterDefinition {
    const char *name;
    bool quiet_ready;
    bool (*requires_network)(const char *url);
    bool (*matches)(const char *url);
    bool (*requires_stable_typography)(const char *url);
    SiteAdapterBeginCallback begin;
    SiteAdapterPumpCallback pump;
    SiteAdapterStatusCallback status;
    SiteAdapterCancelCallback cancel;
    SiteAdapterTakeCallback take;
    SiteAdapterMetricsCallback metrics;
    SiteAdapterErrorCallback error;
    SiteAdapterDestroyCallback destroy;
};

#ifdef TILEFINCH_APP_PROVIDER
extern const SiteAdapterDefinition app_adapter;
const char *provider_history_url(const char *effective);
#endif
#endif
