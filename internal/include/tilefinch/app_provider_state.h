#ifndef TILEFINCH_APP_PROVIDER_STATE_H
#define TILEFINCH_APP_PROVIDER_STATE_H

/* App-selected identity within one signed-in session. Never persisted. */
typedef struct {
    uint64_t login;
    unsigned auth_user;
    char page_id[32];
} BrowserProviderChannel;
#define TILEFINCH_APP_SESSION_FIELDS BrowserProviderChannel provider_channel; bool provider_channel_switching, provider_system_language;
#define TILEFINCH_APP_DOCUMENT_FIELDS BrowserProviderChannel provider_channel;

#endif
