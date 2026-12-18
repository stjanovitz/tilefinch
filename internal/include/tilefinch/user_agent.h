#ifndef TILEFINCH_USER_AGENT_H
#define TILEFINCH_USER_AGENT_H

#include "tilefinch/build_version.h"

#define TILEFINCH_BROWSER_BRAND "Tilefinch"
#define TILEFINCH_BROWSER_BRAND_VERSION "0.1"
#define TILEFINCH_BROWSER_FULL_VERSION TILEFINCH_VERSION_STRING

#if defined(TILEFINCH_LIBRARY)
#if defined(__APPLE__)
#define TILEFINCH_PLATFORM_NAME "macOS"
#define TILEFINCH_PLATFORM_JS_NAME "MacIntel"
#define TILEFINCH_PLATFORM_UA_OS "Macintosh; Intel Mac OS X 10_15_7"
#elif defined(_WIN32)
#define TILEFINCH_PLATFORM_NAME "Windows"
#define TILEFINCH_PLATFORM_JS_NAME "Win32"
#define TILEFINCH_PLATFORM_UA_OS "Windows NT 10.0; Win64; x64"
#elif defined(__linux__)
#define TILEFINCH_PLATFORM_NAME "Linux"
#define TILEFINCH_PLATFORM_JS_NAME "Linux"
#define TILEFINCH_PLATFORM_UA_OS "X11; Linux"
#else
#define TILEFINCH_PLATFORM_NAME "Unknown"
#define TILEFINCH_PLATFORM_JS_NAME ""
#define TILEFINCH_PLATFORM_UA_OS "X11; Tilefinch"
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define TILEFINCH_PLATFORM_ARCH "arm"
#define TILEFINCH_PLATFORM_BITNESS "64"
#elif defined(__arm__) || defined(_M_ARM)
#define TILEFINCH_PLATFORM_ARCH "arm"
#define TILEFINCH_PLATFORM_BITNESS "32"
#elif defined(__x86_64__) || defined(_M_X64)
#define TILEFINCH_PLATFORM_ARCH "x86"
#define TILEFINCH_PLATFORM_BITNESS "64"
#elif defined(__i386__) || defined(_M_IX86)
#define TILEFINCH_PLATFORM_ARCH "x86"
#define TILEFINCH_PLATFORM_BITNESS "32"
#elif defined(__riscv) && defined(__riscv_xlen) && __riscv_xlen == 64
#define TILEFINCH_PLATFORM_ARCH "riscv"
#define TILEFINCH_PLATFORM_BITNESS "64"
#elif defined(__LP64__) || defined(_WIN64)
#define TILEFINCH_PLATFORM_ARCH ""
#define TILEFINCH_PLATFORM_BITNESS "64"
#else
#define TILEFINCH_PLATFORM_ARCH ""
#define TILEFINCH_PLATFORM_BITNESS "32"
#endif

#define TILEFINCH_PLATFORM_MOBILE_CH "?0"
#define TILEFINCH_PLATFORM_MOBILE_JS 0
#define TILEFINCH_PLATFORM_FORM_FACTOR "Desktop"
#define TILEFINCH_PLATFORM_MODEL ""
#define TILEFINCH_PLATFORM_VERSION ""
#define TILEFINCH_PLATFORM_IS_LIBRARY 1

/*
 * Keep network and JavaScript identity aligned for standalone library embeds,
 * reporting the host platform rather than the PSP hardware profile.
 */
#define TILEFINCH_BROWSER_USER_AGENT                                      \
    "Mozilla/5.0 (" TILEFINCH_PLATFORM_UA_OS "; Tilefinch/"               \
    TILEFINCH_BROWSER_BRAND_VERSION ") "                                  \
    "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 "              \
    "Safari/605.1.15"
#else
/*
 * Keep network and JavaScript identity aligned.  The iPhone/WebKit/Safari
 * fields are compatibility tokens, as in mainstream browser user agents;
 * Tilefinch and the actual PSP platform remain explicit in the same product
 * comment.  navigator.platform and User-Agent Client Hints report the real
 * platform and capabilities rather than copying the compatibility profile.
 */
#define TILEFINCH_BROWSER_USER_AGENT                                      \
    "Mozilla/5.0 (iPhone; PlayStation Portable; Tilefinch/0.1) "         \
    "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 "               \
    "Mobile/15E148 Safari/604.1"

#define TILEFINCH_PLATFORM_NAME "PlayStation Portable"
#define TILEFINCH_PLATFORM_JS_NAME "PSP"
#define TILEFINCH_PLATFORM_ARCH "MIPS"
#define TILEFINCH_PLATFORM_BITNESS "32"
#define TILEFINCH_PLATFORM_MOBILE_CH "?1"
#define TILEFINCH_PLATFORM_MOBILE_JS 1
#define TILEFINCH_PLATFORM_FORM_FACTOR "Mobile"
#define TILEFINCH_PLATFORM_MODEL "PSP-3000"
#define TILEFINCH_PLATFORM_VERSION "6.61"
#define TILEFINCH_PLATFORM_IS_LIBRARY 0
#endif

#endif
