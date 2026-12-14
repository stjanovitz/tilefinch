#include "../src/fetch_peer.h"

#undef NDEBUG
#include <assert.h>

int main(void)
{
#if LIBCURL_VERSION_NUM >= 0x075000
    /* Invoke through a callback, as libcurl does. No DNS or live peers. */
    curl_prereq_callback volatile check = fetch_private_network_prerequisite;
    struct {
        char *ip;
        bool blocked;
    } peers[] = {
        {"192.0.2.10", false}, {"198.51.100.77", false},
        {"127.0.0.1", true}, {"192.168.1.10", true},
        {"169.254.1.1", true}, {"not-an-address", true}, {NULL, true},
#if defined(AF_INET6) && !defined(__PSP__)
        {"2001:db8::1", false}, {"::1", true},
        {"::ffff:192.0.2.10", false}, {"::ffff:127.0.0.1", true},
#endif
    };
    for (size_t i = 0; i < sizeof(peers) / sizeof(peers[0]); i++) {
        FetchPrivateNetworkGuard guard = {.required = true};
        int result = check(&guard, peers[i].ip, NULL, 443, 0);
        assert(result == (peers[i].blocked ? CURL_PREREQFUNC_ABORT : CURL_PREREQFUNC_OK));
        assert(guard.blocked == peers[i].blocked);
    }
#endif
    return 0;
}
