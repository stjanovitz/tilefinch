/* Exercise the pinned library's real TLS cache key builder without a
 * network, a certificate or any session data. */
#include "curl_setup.h"
#include "urldata.h"
#include "peer.h"
#include "protocol.h"
#include "vtls/vtls.h"
#include "vtls/vtls_scache.h"

#include <stdio.h>
#include <string.h>

static char *session_key(const struct Curl_scheme *scheme, uint16_t port)
{
    struct Curl_peer origin = {0};
    struct ssl_peer peer = {0};
    struct ssl_primary_config config = {0};
    char *key = NULL;
    char hostname[] = "example.test";
    origin.hostname = hostname;
    origin.port = port;
    origin.scheme = scheme;
    peer.origin = &origin;
    peer.transport = TRNSPRT_TCP;
    config.verifypeer = TRUE;
    config.verifyhost = TRUE;
    if (Curl_ssl_peer_key_make(&peer, &config, "test", &key) != CURLE_OK)
        return NULL;
    return key;
}

int main(void)
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return 1;
    char *https = session_key(&Curl_scheme_https, 443);
    char *again = session_key(&Curl_scheme_https, 443);
    char *other = session_key(&Curl_scheme_https, 8443);
    char *wss = session_key(&Curl_scheme_wss, 443);
    int failed = 1;
    if (!https || !again || !other || !wss)
        fputs("could not build TLS cache keys\n", stderr);
    else if (strcmp(https, again) || !strcmp(https, other))
        fputs("same-scheme or port control failed\n", stderr);
    else if (!strcmp(https, wss))
        fputs("HTTPS and WSS shared a TLS cache key\n", stderr);
    else if (!strncmp(https, "example.test:443:", sizeof("example.test:443:") - 1) ||
             !strncmp(wss, "example.test:443:", sizeof("example.test:443:") - 1))
        fputs("legacy scheme-less key still accepted\n", stderr);
    else
        failed = 0;
    curl_free(wss);
    curl_free(other);
    curl_free(again);
    curl_free(https);
    curl_global_cleanup();
    return failed;
}
