#ifndef TILEFINCH_FETCH_PEER_H
#define TILEFINCH_FETCH_PEER_H

#include <stdbool.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <curl/curl.h>

typedef struct {
    bool required;
    bool blocked;
} FetchPrivateNetworkGuard;

/* The ranges a public page may not reach: this network (0/8), private
   (RFC 1918), shared (100.64/10), loopback, link-local, benchmarking
   (198.18/15), multicast (224/4, where SSDP and mDNS answer from the home
   network) and reserved (240/4, which includes limited broadcast). */
static bool fetch_private_ipv4(const unsigned char address[4])
{
    return address[0] == 0u || address[0] == 10u || address[0] == 127u
        || address[0] >= 224u
        || (address[0] == 100u && (address[1] & 0xc0u) == 0x40u)
        || (address[0] == 169u && address[1] == 254u)
        || (address[0] == 172u && address[1] >= 16u && address[1] <= 31u)
        || (address[0] == 192u && address[1] == 168u)
        || (address[0] == 198u && (address[1] & 0xfeu) == 18u);
}

#if !defined(__PSP__)
static bool fetch_private_ipv6(const unsigned char address[16])
{
    static const unsigned char unspecified[16] = {0};
    static const unsigned char loopback[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1
    };
    static const unsigned char mapped_prefix[12] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff
    };
    static const unsigned char nat64_well_known[12] = {
        0x00, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0
    };
    static const unsigned char nat64_local[6] = {
        0x00, 0x64, 0xff, 0x9b, 0x00, 0x01
    };
    return memcmp(address, unspecified, sizeof(unspecified)) == 0
        || memcmp(address, loopback, sizeof(loopback)) == 0
        || (address[0] & 0xfeu) == 0xfcu
        || (address[0] == 0xfeu && (address[1] & 0xc0u) == 0x80u)
        || (address[0] == 0xfeu && (address[1] & 0xc0u) == 0xc0u)
        || address[0] == 0xffu
        || memcmp(address, nat64_local, sizeof(nat64_local)) == 0
        || (memcmp(address, nat64_well_known, sizeof(nat64_well_known)) == 0
            && fetch_private_ipv4(address + sizeof(nat64_well_known)))
        || (memcmp(address, mapped_prefix, sizeof(mapped_prefix)) == 0
            && fetch_private_ipv4(address + sizeof(mapped_prefix)));
}
#endif

#if LIBCURL_VERSION_NUM >= 0x075000 /* 7.80.0 */
static int fetch_private_network_prerequisite(
    void *opaque, char *primary_ip, char *local_ip,
    int primary_port, int local_port)
{
    (void) local_ip; (void) primary_port; (void) local_port;
    FetchPrivateNetworkGuard *guard = opaque;
    if (guard == NULL || !guard->required) return CURL_PREREQFUNC_OK;
    /* libcurl supplies a numeric peer, not a socket address. Parse into
       bytes directly: writing sockaddr_in and reading sockaddr_storage
       through an unrelated pointer can lose the family under optimization. */
    unsigned char ipv4[4];
    if (primary_ip && inet_pton(AF_INET, primary_ip, ipv4) == 1) {
        if (!fetch_private_ipv4(ipv4)) return CURL_PREREQFUNC_OK;
    }
#if defined(AF_INET6) && !defined(__PSP__)
    else {
        unsigned char ipv6[16];
        if (primary_ip && inet_pton(AF_INET6, primary_ip, ipv6) == 1
            && !fetch_private_ipv6(ipv6)) return CURL_PREREQFUNC_OK;
    }
#endif
    guard->blocked = true;
    return CURL_PREREQFUNC_ABORT;
}
#endif

#endif
