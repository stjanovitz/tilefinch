include(ExternalProject)

set(TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.7-client-safety.patch")
set(TILEFINCH_CURL_SCHEME_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-session-scheme.patch")

option(TILEFINCH_PSP_HTTP2
    "Enable nghttp2-backed HTTP/2 with HTTP/1.1 fallback on PSP" ON)
option(TILEFINCH_PSP_SECTIONED_ZLIB
    "Build the pinned SDK zlib version with linker-discardable sections for owned PSP transport" ON)
option(TILEFINCH_PSP_TRANSPORT_LTO
    "Build the owned curl and nghttp2 as LTO objects (OFF: faster relink, over the PSP .text limit, development only)" ON)
# Allegrex maddu multiply-accumulate core for mbed TLS's bignum inner loop
# (patches/mbedtls-3.6.6-psp-bnmul.patch). Mbed TLS 3.6.7 already ships a
# generic MIPS32 MULADDC block and that block is already active on this
# target; this option swaps it for an Allegrex-specific one. OFF until the
# crypto selftest EBOOT has run green under PPSSPP for the configuration
# being shipped -- a wrong carry here corrupts signatures silently, so the
# default may only flip with that gate passed. See
# docs/engineering/PSP_TRANSPORT.md.
option(TILEFINCH_PSP_ALLEGREX_BIGNUM_ASM
    "Use the Allegrex maddu MULADDC core in mbed TLS instead of the stock MIPS32 one"
    OFF)
# Project Everest's formally-verified Curve25519 for the x25519 key exchange
# (docs/engineering/PSP_TRANSPORT.md). Mbed TLS 3.6.7 always builds
# libeverest.a, but with MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED off the everest
# translation units compile to empty objects and x25519 runs the generic ECP
# ladder. Defining the macro for the whole mbedTLS build (the same -D
# mechanism the bignum core uses) makes ecdh route Curve25519 through the
# HACL* scalar-mult. Unlike the hand-written bignum asm this is verified
# upstream code that computes the identical X25519 output, so it defaults ON;
# the crypto-selftest EBOOT (RFC 7748 known-answer vectors, Everest vs the
# generic path) is the gate, and a hardware run is the last confirmation.
option(TILEFINCH_PSP_EVEREST_X25519
    "Use Project Everest's verified Curve25519 for mbed TLS x25519 ECDH"
    ON)
set(TILEFINCH_PSP_TRANSPORT_CACHE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cache" CACHE PATH
    "Offline cache populated by scripts/fetch-psp-transport-deps.sh")

set(TILEFINCH_PSP_TRANSPORT_IS_OWNED OFF)
set(TILEFINCH_PSP_ZLIB_LIBRARY z)
set(TILEFINCH_PSP_TRANSPORT_LIBRARIES
    curl mbedtls mbedx509 mbedcrypto z)
set(TILEFINCH_PSP_CRYPTO_LIBRARIES mbedcrypto)
set(TILEFINCH_PSP_TRANSPORT_DEPENDENCY "")

# The PSP entropy source (docs/engineering/PSP_TRANSPORT.md "Entropy"). It is
# built for every PSP transport mode because the DNS stub draws its query IDs
# from it; only the owned mbed TLS build below also registers it as the TLS
# RNG's strong source. It carries its own SHA-256 object: it is linked after
# libmbedcrypto, whose entropy module is what pulls it in, and an archive
# scanned earlier (tilefinch_core) cannot satisfy a reference made that late.
# Both copies define exactly the same symbols, so the linker takes whichever
# it reaches first and never needs the other.
if(PSP)
    add_library(tilefinch_psp_entropy STATIC
        src/psp_entropy.c
        src/psp_entropy_pool.c
        src/sha256.c)
    target_include_directories(tilefinch_psp_entropy PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/internal/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_options(tilefinch_psp_entropy PRIVATE -Wall -Wextra)
    # Validation builds only: the raw-sample hooks for the capture recorder
    # (src/psp_entropy_capture.h, src/psp_app/psp_app_validation_entropy.c)
    # and the status lines on stdout when no report sink is installed.
    if(TILEFINCH_PSP_VALIDATION_LOG)
        target_compile_definitions(tilefinch_psp_entropy PRIVATE
            TILEFINCH_PSP_ENTROPY_CAPTURE=1 TILEFINCH_PSP_VALIDATION_LOG=1)
    endif()
endif()

if(NOT PSP OR PSP_BROWSER_CURL_STUB)
    return()
endif()

set(TILEFINCH_PSP_TRANSPORT_IS_OWNED ON)
set(_transport_prefix "${CMAKE_CURRENT_BINARY_DIR}/psp-transport/prefix")
set(_transport_mbedtls_config
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/psp_transport/mbedtls_user_config.h")
# SSL role selection changes public struct layouts. External libcurl and
# native consumers must see the same user config as the Mbed TLS libraries.
set(_transport_mbedtls_consumer_flags
    " -DMBEDTLS_USER_CONFIG_FILE=\\\"${_transport_mbedtls_config}\\\"")
set(_transport_lock
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/psp_transport/dependencies.lock")
set(_mbedtls_archive "${TILEFINCH_PSP_TRANSPORT_CACHE}/mbedtls-3.6.7.tar.bz2")
set(_curl_archive "${TILEFINCH_PSP_TRANSPORT_CACHE}/curl-8.22.0.tar.xz")
set(_nghttp2_archive
    "${TILEFINCH_PSP_TRANSPORT_CACHE}/nghttp2-1.69.0.tar.xz")
set(_zlib_archive "${TILEFINCH_PSP_TRANSPORT_CACHE}/zlib-1.3.1.tar.gz")
set(_zlib_hash 17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c)

if(NOT EXISTS "${_transport_lock}")
    message(FATAL_ERROR "Missing PSP transport lock file: ${_transport_lock}")
endif()
file(READ "${_transport_lock}" _transport_lock_contents)
foreach(_locked_dependency IN ITEMS
        "curl|8.22.0|curl-8.22.0.tar.xz|f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7|https://curl.se/download/curl-8.22.0.tar.xz"
        "mbedtls|3.6.7|mbedtls-3.6.7.tar.bz2|a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6|https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.7/mbedtls-3.6.7.tar.bz2"
        "nghttp2|1.69.0|nghttp2-1.69.0.tar.xz|1fb324b6ec2c56f6bde0658f4139ffd8209fa9e77ce98fd7a5f63af8d0e508ad|https://github.com/nghttp2/nghttp2/releases/download/v1.69.0/nghttp2-1.69.0.tar.xz"
        "zlib|1.3.1|zlib-1.3.1.tar.gz|${_zlib_hash}|https://github.com/madler/zlib/archive/v1.3.1.tar.gz")
    string(FIND "${_transport_lock_contents}" "${_locked_dependency}"
        _locked_dependency_at)
    if(_locked_dependency_at EQUAL -1)
        message(FATAL_ERROR
            "PSP transport lock and CMake dependency declarations disagree")
    endif()
endforeach()

foreach(_archive IN ITEMS "${_mbedtls_archive}" "${_curl_archive}")
    if(NOT EXISTS "${_archive}")
        message(FATAL_ERROR
            "Missing PSP transport source ${_archive}. Run scripts/fetch-psp-transport-deps.sh first.")
    endif()
endforeach()
if(TILEFINCH_PSP_HTTP2 AND NOT EXISTS "${_nghttp2_archive}")
    message(FATAL_ERROR
        "Missing PSP HTTP/2 source ${_nghttp2_archive}. Run scripts/fetch-psp-transport-deps.sh first.")
endif()
if(TILEFINCH_PSP_SECTIONED_ZLIB AND NOT EXISTS "${_zlib_archive}")
    message(FATAL_ERROR
        "Missing PSP zlib source ${_zlib_archive}. Run scripts/fetch-psp-transport-deps.sh first.")
endif()

file(MAKE_DIRECTORY "${_transport_prefix}/include")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_transport_lock}"
    "${_transport_mbedtls_config}"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp-bnmul.patch"
    "${TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH}"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-psp.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-http2-upload-lifetime.patch"
    "${TILEFINCH_CURL_SCHEME_PATCH}")

# The bignum patch is applied unconditionally so the extracted tree is the
# same whichever way the option is set; the block it adds is inert unless
# TILEFINCH_ALLEGREX_MULADDC is defined, and the stock MIPS32 block stays
# byte-for-byte upstream and takes over when it is not.
set(_mbedtls_bignum_flags "")
if(TILEFINCH_PSP_ALLEGREX_BIGNUM_ASM)
    set(_mbedtls_bignum_flags " -DTILEFINCH_ALLEGREX_MULADDC=1")
endif()

# Everest is selected by defining MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED for the
# whole mbedTLS build; a command-line -D is seen by mbedtls_config.h and by the
# guarded everest translation units alike. It changes the mbedtls_ecdh_context
# layout, so consumers that touch that struct must be built with the same macro
# (the crypto-selftest EBOOT is, in cmake/TilefinchTargets.cmake); curl only
# uses the high-level SSL API and never sees the context.
set(_mbedtls_everest_flags "")
if(TILEFINCH_PSP_EVEREST_X25519)
    set(_mbedtls_everest_flags " -DMBEDTLS_ECDH_VARIANT_EVEREST_ENABLED=1")
endif()

# ExternalProject dependencies do not inherit the parent directory's compile
# options. Give them the same stable virtual source roots so __FILE__, debug
# data, and macro-expanded paths cannot disclose the release builder's home.
string(CONCAT _transport_prefix_map_flags
    " -ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
    " -fdebug-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
    " -fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
    " -ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build"
    " -fdebug-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build"
    " -fmacro-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build")
if(DEFINED ENV{PSPDEV} AND NOT "$ENV{PSPDEV}" STREQUAL "")
    string(APPEND _transport_prefix_map_flags
        " -ffile-prefix-map=$ENV{PSPDEV}=/pspdev"
        " -fdebug-prefix-map=$ENV{PSPDEV}=/pspdev"
        " -fmacro-prefix-map=$ENV{PSPDEV}=/pspdev")
endif()

# Clear explicit archive/header paths on a switch back to the SDK; the
# nested CMake cache otherwise remembers arguments removed by the parent.
set(_curl_zlib_args "-UZLIB_INCLUDE_DIR" "-UZLIB_LIBRARY")
if(TILEFINCH_PSP_SECTIONED_ZLIB)
    # Match zlib 1.3.1-8 from PSPDEV, including Release optimization, but
    # for the compressor (PspZlibEncoderSize.cmake) and section placement;
    # the linker drops unreferenced APIs.
    set(_zlib_prefix "${CMAKE_CURRENT_BINARY_DIR}/psp-transport/zlib")
    set(ZLIB_INCLUDE_DIR "${_zlib_prefix}/include")
    set(ZLIB_LIBRARY "${_zlib_prefix}/build/libz.a")
    file(MAKE_DIRECTORY "${ZLIB_INCLUDE_DIR}")
    ExternalProject_Add(tilefinch_psp_zlib_build
        URL "${_zlib_archive}"
        URL_HASH "SHA256=${_zlib_hash}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        PREFIX "${_zlib_prefix}"
        BINARY_DIR "${_zlib_prefix}/build"
        CMAKE_ARGS
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DCMAKE_BUILD_TYPE=Release"
            "-DCMAKE_PROJECT_INCLUDE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/PspZlibEncoderSize.cmake"
            "-DCMAKE_C_FLAGS=-ffunction-sections -fdata-sections${_transport_prefix_map_flags}"
            "-DBUILD_SHARED_LIBS=OFF"
            "-DZLIB_BUILD_EXAMPLES=OFF"
            "-DUNIX:BOOL=ON"
        BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --target zlibstatic
        BUILD_BYPRODUCTS "${ZLIB_LIBRARY}"
        # Upstream also defines a shared-library target, which the PSP
        # toolchain turns into a second static archive. Stage only the
        # headers and use the single archive built by zlibstatic.
        INSTALL_COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            <SOURCE_DIR>/zlib.h <BINARY_DIR>/zconf.h "${ZLIB_INCLUDE_DIR}")
    add_library(tilefinch_psp_zlib STATIC IMPORTED)
    set_target_properties(tilefinch_psp_zlib PROPERTIES
        IMPORTED_LOCATION "${ZLIB_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ZLIB_INCLUDE_DIR}")
    add_dependencies(tilefinch_psp_zlib tilefinch_psp_zlib_build)
    # FreeType calls FindZLIB; give it the very same target as core/curl,
    # rather than leaving a second SDK archive on the final link line.
    add_library(ZLIB::ZLIB ALIAS tilefinch_psp_zlib)
    set(TILEFINCH_PSP_ZLIB_LIBRARY tilefinch_psp_zlib)
    set(_curl_zlib_args
        "-DZLIB_INCLUDE_DIR=${ZLIB_INCLUDE_DIR}"
        "-DZLIB_LIBRARY=${ZLIB_LIBRARY}")
endif()

# With TILEFINCH_PSP_TRANSPORT_LTO (the default), curl and nghttp2 compile
# to fat LTO objects. The compact PSP link (cmake/TilefinchPspCompactLink.cmake)
# optimizes them in its single LTO partition together with the browser, which
# keeps the image under the .text limit; a link without LTO uses the regular
# code the same objects carry. By default Mbed TLS and zlib stay ordinary. OFF
# builds curl and nghttp2 as ordinary objects too, for a faster relink, but
# the image then exceeds the limit (CheckPspTextSize.cmake says so): it is
# for local development trees only (docs/DEVELOPMENT.md, PSP cross-build).
# The flags are always passed, so switching the option on an existing tree
# reconfigures and rebuilds the sub-builds with no cache to delete.
set(_transport_lto_flags "")
if(TILEFINCH_PSP_TRANSPORT_LTO)
    set(_transport_lto_flags " -flto -ffat-lto-objects")
else()
    message(WARNING "TILEFINCH_PSP_TRANSPORT_LTO is OFF: curl and nghttp2 "
        "are built without LTO and the browser exceeds the PSP .text limit. "
        "Local development tree only, never a shipping or baseline build.")
endif()

option(TILEFINCH_PSP_MBEDTLS_LTO
    "Experimentally include Mbed TLS in the compact PSP transport link" OFF)
set(_mbedtls_lto_flags "")
if(TILEFINCH_PSP_MBEDTLS_LTO)
    if(NOT TILEFINCH_PSP_TRANSPORT_LTO)
        message(FATAL_ERROR "Mbed TLS LTO requires TILEFINCH_PSP_TRANSPORT_LTO")
    endif()
    set(_mbedtls_lto_flags "${_transport_lto_flags}")
endif()

ExternalProject_Add(tilefinch_psp_mbedtls
    URL "${_mbedtls_archive}"
    URL_HASH
        SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${CMAKE_CURRENT_BINARY_DIR}/psp-transport/mbedtls"
    PATCH_COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp.patch"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
        COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp-bnmul.patch"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
        COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH}"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
    CMAKE_ARGS
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DCMAKE_INSTALL_PREFIX=${_transport_prefix}"
        "-DCMAKE_BUILD_TYPE=MinSizeRel"
        "-DCMAKE_C_FLAGS=-G0 -D_DEFAULT_SOURCE -ffunction-sections -fdata-sections${_mbedtls_lto_flags}${_transport_prefix_map_flags}${_mbedtls_bignum_flags}${_mbedtls_everest_flags}"
        "-DENABLE_PROGRAMS=OFF"
        "-DENABLE_TESTING=OFF"
        "-DMBEDTLS_USER_CONFIG_FILE=${_transport_mbedtls_config}"
    BUILD_BYPRODUCTS
        "${_transport_prefix}/lib/libmbedcrypto.a"
        "${_transport_prefix}/lib/libmbedtls.a"
        "${_transport_prefix}/lib/libmbedx509.a"
        "${_transport_prefix}/lib/libeverest.a"
        "${_transport_prefix}/lib/libp256m.a")
ExternalProject_Add_Step(tilefinch_psp_mbedtls user-config
    COMMAND "${CMAKE_COMMAND}" -E true
    DEPENDS "${_transport_mbedtls_config}"
    DEPENDERS configure)
ExternalProject_Add_Step(tilefinch_psp_mbedtls patch-files
    COMMAND "${CMAKE_COMMAND}" -E true
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp.patch"
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/mbedtls-3.6.6-psp-bnmul.patch"
        "${TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH}"
    DEPENDERS download
    INDEPENDENT TRUE)

set(_nghttp2_dependency "")
set(_nghttp2_library "")
if(TILEFINCH_PSP_HTTP2)
    ExternalProject_Add(tilefinch_psp_nghttp2
        URL "${_nghttp2_archive}"
        URL_HASH
            SHA256=1fb324b6ec2c56f6bde0658f4139ffd8209fa9e77ce98fd7a5f63af8d0e508ad
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        PREFIX "${CMAKE_CURRENT_BINARY_DIR}/psp-transport/nghttp2"
        CMAKE_ARGS
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DCMAKE_INSTALL_PREFIX=${_transport_prefix}"
            "-DCMAKE_BUILD_TYPE=MinSizeRel"
            "-DCMAKE_C_FLAGS=-G0 -ffunction-sections -fdata-sections${_transport_lto_flags}${_transport_prefix_map_flags}"
            "-DBUILD_SHARED_LIBS=OFF"
            "-DBUILD_STATIC_LIBS=ON"
            "-DENABLE_LIB_ONLY=ON"
            "-DENABLE_THREADS=OFF"
            "-DENABLE_APP=OFF"
            "-DENABLE_EXAMPLES=OFF"
            "-DENABLE_HPACK_TOOLS=OFF"
            "-DENABLE_HTTP3=OFF"
        BUILD_BYPRODUCTS "${_transport_prefix}/lib/libnghttp2.a")
    set(_nghttp2_dependency tilefinch_psp_nghttp2)
    set(_nghttp2_library "${_transport_prefix}/lib/libnghttp2.a")
endif()

set(_curl_dependencies tilefinch_psp_mbedtls)
if(TILEFINCH_PSP_SECTIONED_ZLIB)
    list(APPEND _curl_dependencies tilefinch_psp_zlib_build)
endif()
set(_curl_nghttp2_args "-DUSE_NGHTTP2=OFF")
if(_nghttp2_dependency)
    list(APPEND _curl_dependencies "${_nghttp2_dependency}")
    set(_curl_nghttp2_args
        "-DUSE_NGHTTP2=ON"
        "-DNGHTTP2_INCLUDE_DIR=${_transport_prefix}/include"
        "-DNGHTTP2_LIBRARY=${_nghttp2_library}")
endif()
ExternalProject_Add(tilefinch_psp_curl
    URL "${_curl_archive}"
    URL_HASH
        SHA256=f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${CMAKE_CURRENT_BINARY_DIR}/psp-transport/curl"
    DEPENDS ${_curl_dependencies}
    PATCH_COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-psp.patch"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
        COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-http2-upload-lifetime.patch"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
        COMMAND
        "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
        "-DPATCH_FILE=${TILEFINCH_CURL_SCHEME_PATCH}"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
    CMAKE_ARGS
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DCMAKE_INSTALL_PREFIX=${_transport_prefix}"
        "-DCMAKE_BUILD_TYPE=MinSizeRel"
        "-DCMAKE_C_FLAGS=-G0 -D_DEFAULT_SOURCE -ffunction-sections -fdata-sections${_transport_lto_flags} -DTILEFINCH_CURL_KEEP_STRERROR=1 -DTILEFINCH_CURL_NO_CERTINFO=1 -DTILEFINCH_CURL_NO_CLIENT_CERT=1 -DTILEFINCH_CURL_NO_CIPHER_LIST=1${_transport_prefix_map_flags}${_transport_mbedtls_consumer_flags}"
        "-DCMAKE_PREFIX_PATH=${_transport_prefix}"
        "-DCURL_USE_CMAKECONFIG=OFF"
        "-DCURL_USE_PKGCONFIG=OFF"
        "-DMBEDTLS_INCLUDE_DIR=${_transport_prefix}/include"
        "-DMBEDTLS_LIBRARY=${_transport_prefix}/lib/libmbedtls.a"
        "-DMBEDX509_LIBRARY=${_transport_prefix}/lib/libmbedx509.a"
        "-DMBEDCRYPTO_LIBRARY=${_transport_prefix}/lib/libmbedcrypto.a"
        "-DBUILD_SHARED_LIBS=OFF"
        "-DBUILD_STATIC_LIBS=ON"
        "-DBUILD_CURL_EXE=OFF"
        "-DBUILD_EXAMPLES=OFF"
        "-DBUILD_LIBCURL_DOCS=OFF"
        "-DBUILD_MISC_DOCS=OFF"
        "-DBUILD_TESTING=OFF"
        "-DPICKY_COMPILER=OFF"
        "-DCURL_USE_MBEDTLS=ON"
        "-DCURL_USE_OPENSSL=OFF"
        # Compile in curl_easy_ssls_export/import (OFF upstream) so Tilefinch
        # can serialize TLS sessions to the stick and resume across boots.
        # See docs/engineering/PSP_TRANSPORT.md.
        "-DUSE_SSLS_EXPORT=ON"
        "-DCURL_USE_LIBPSL=OFF"
        "-DCURL_BROTLI=OFF"
        "-DCURL_ZSTD=OFF"
        "-DCURL_ZLIB=ON"
        ${_curl_zlib_args}
        # HTTP_ONLY also compiles curl's WebSocket framing API out. Keep the
        # same protocol footprint explicitly while admitting WS/WSS, which
        # reuse the HTTP/TLS implementation and existing multi worker.
        "-DHTTP_ONLY=OFF"
        "-DCURL_DISABLE_DICT=ON"
        "-DCURL_DISABLE_FILE=ON"
        "-DCURL_DISABLE_FTP=ON"
        "-DCURL_DISABLE_GOPHER=ON"
        "-DCURL_DISABLE_IMAP=ON"
        "-DCURL_DISABLE_IPFS=ON"
        "-DCURL_DISABLE_LDAP=ON"
        "-DCURL_DISABLE_LDAPS=ON"
        "-DCURL_DISABLE_MQTT=ON"
        "-DCURL_DISABLE_POP3=ON"
        "-DCURL_DISABLE_RTSP=ON"
        "-DCURL_DISABLE_SMTP=ON"
        "-DCURL_DISABLE_TELNET=ON"
        "-DCURL_DISABLE_TFTP=ON"
        "-DCURL_DISABLE_WEBSOCKETS=OFF"
        "-DENABLE_IPV6=OFF"
        "-DENABLE_THREADED_RESOLVER=OFF"
        "-DENABLE_UNIX_SOCKETS=OFF"
        "-DCURL_DISABLE_COOKIES=ON"
        "-DCURL_DISABLE_HSTS=ON"
        "-DCURL_DISABLE_ALTSVC=ON"
        "-DCURL_DISABLE_NETRC=ON"
        "-DCURL_DISABLE_DOH=ON"
        "-DCURL_DISABLE_SOCKETPAIR=ON"
        # Browser-owned request bodies and UI progress do not use curl's
        # multipart builder or terminal meter. Direct sockets are required
        # for PSP private-network policy; no proxy configuration is exposed.
        "-DCURL_DISABLE_PROXY=ON"
        "-DCURL_DISABLE_AWS=ON"
        "-DCURL_DISABLE_MIME=ON"
        "-DCURL_DISABLE_FORM_API=ON"
        "-DCURL_DISABLE_PROGRESS_METER=ON"
        "-DCURL_DISABLE_GETOPTIONS=ON"
        # curl never holds a credential: no CURLOPT_USERPWD/USERNAME/
        # PASSWORD/HTTPAUTH/XOAUTH2_BEARER is set, netrc and proxies are off,
        # tilefinch_url_parse rejects every URL with userinfo before it can
        # reach CURLOPT_URL, and the browser follows redirects itself. With
        # no credentials curl's auth code only records which schemes a 401
        # offered (CURLINFO_HTTPAUTH_AVAIL, never read). Compiling the schemes
        # out drops Digest and its MD5/SHA-512/256 helpers; NTLM, SPNEGO and
        # Kerberos were never built (no GSSAPI, no CURL_ENABLE_NTLM).
        "-DCURL_DISABLE_HTTP_AUTH=ON"
        "-DCURL_DISABLE_BASIC_AUTH=ON"
        "-DCURL_DISABLE_BEARER_AUTH=ON"
        "-DCURL_DISABLE_DIGEST_AUTH=ON"
        "-DCURL_DISABLE_KERBEROS_AUTH=ON"
        "-DCURL_DISABLE_NEGOTIATE_AUTH=ON"
        # curl parses dates only for If-Modified-Since/Last-Modified
        # (CURLOPT_TIMECONDITION/FILETIME, never set), cookies, HSTS and
        # alt-svc (all off) and Retry-After, whose value lands only in
        # CURLINFO_RETRY_AFTER, which the browser never reads. The browser
        # does its own HTTP date handling.
        "-DCURL_DISABLE_PARSEDATE=ON"
        # Sockets are never bound to a local interface, address or port
        # (no CURLOPT_INTERFACE/LOCALPORT/LOCALPORTRANGE); curl's bindlocal()
        # returned before any syscall when none is set.
        "-DCURL_DISABLE_BINDLOCAL=ON"
        # Tilefinch never sets CURLOPT_VERBOSE or a debug callback, so curl's
        # infof()/CURL_TRC_* trace text is never produced. Compile it out.
        # Upstream also folds the curl_*_strerror() tables into this switch;
        # the browser shows those messages, so the PSP patch keeps them under
        # TILEFINCH_CURL_KEEP_STRERROR (set in CMAKE_C_FLAGS above).
        "-DCURL_DISABLE_VERBOSE_STRINGS=ON"
        # CURLOPT_CERTINFO is never set either; TILEFINCH_CURL_NO_CERTINFO
        # (CMAKE_C_FLAGS above) compiles the Mbed TLS backend's certificate
        # extraction, and with it curl's ASN.1 formatter, out.
        # TILEFINCH_CURL_NO_CLIENT_CERT likewise compiles out the client
        # certificate and private-key loaders: no CURLOPT_SSLCERT, SSLKEY or
        # their blobs is ever set, and setting one now fails as not built in.
        # TILEFINCH_CURL_NO_CIPHER_LIST compiles out curl's cipher-list
        # parser: CURLOPT_SSL_CIPHER_LIST/TLS13_CIPHERS are never set, so the
        # ClientHello always carries mbedtls_ssl_list_ciphersuites(), which
        # is still what is installed.
        ${_curl_nghttp2_args}
    BUILD_BYPRODUCTS "${_transport_prefix}/lib/libcurl.a")
ExternalProject_Add_Step(tilefinch_psp_curl user-config
    COMMAND "${CMAKE_COMMAND}" -E true
    DEPENDS "${_transport_mbedtls_config}"
    DEPENDERS configure)
# The patch step only reruns when its command line changes. Re-extract the
# pristine archive whenever the patch file itself changes, so an existing
# build tree never keeps a source tree patched by an older revision.
ExternalProject_Add_Step(tilefinch_psp_curl patch-file
    COMMAND "${CMAKE_COMMAND}" -E true
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-psp.patch"
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/curl-8.22.0-http2-upload-lifetime.patch"
        "${TILEFINCH_CURL_SCHEME_PATCH}"
    DEPENDERS download
    INDEPENDENT TRUE)

# mbed TLS's MBEDTLS_ENTROPY_HARDWARE_ALT hook. Linked immediately after
# libmbedcrypto on both interfaces below, so any executable whose link pulls
# in entropy.o (curl, PSA, the launcher's update verifier, the crypto
# selftest) resolves mbedtls_hardware_poll to this source and nothing else.
add_library(tilefinch_psp_entropy_mbedtls STATIC src/psp_entropy_mbedtls.c)
add_dependencies(tilefinch_psp_entropy_mbedtls tilefinch_psp_mbedtls)
target_include_directories(tilefinch_psp_entropy_mbedtls PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/internal/include"
    "${_transport_prefix}/include")
target_compile_definitions(tilefinch_psp_entropy_mbedtls PRIVATE
    MBEDTLS_USER_CONFIG_FILE="${_transport_mbedtls_config}")
target_compile_options(tilefinch_psp_entropy_mbedtls PRIVATE -Wall -Wextra)

add_library(tilefinch_psp_transport INTERFACE)
add_dependencies(tilefinch_psp_transport tilefinch_psp_curl)
target_include_directories(tilefinch_psp_transport INTERFACE
    "${_transport_prefix}/include")
target_compile_definitions(tilefinch_psp_transport INTERFACE
    MBEDTLS_USER_CONFIG_FILE="${_transport_mbedtls_config}"
    TILEFINCH_PSP_OWNED_TRANSPORT=1
    TILEFINCH_PSP_CURL_NO_PROXY=1
    TILEFINCH_PSP_CURL_VERSION="8.22.0"
    TILEFINCH_PSP_MBEDTLS_VERSION="3.6.7"
    TILEFINCH_PSP_NGHTTP2_VERSION="1.69.0")
target_link_libraries(tilefinch_psp_transport INTERFACE
    "${_transport_prefix}/lib/libcurl.a")
if(TILEFINCH_PSP_HTTP2)
    target_link_libraries(tilefinch_psp_transport INTERFACE
        "${_transport_prefix}/lib/libnghttp2.a")
    target_compile_definitions(tilefinch_psp_transport INTERFACE
        TILEFINCH_PSP_HTTP2=1)
endif()
target_link_libraries(tilefinch_psp_transport INTERFACE
    "${_transport_prefix}/lib/libmbedtls.a"
    "${_transport_prefix}/lib/libmbedx509.a"
    "${_transport_prefix}/lib/libmbedcrypto.a"
    tilefinch_psp_entropy_mbedtls
    tilefinch_psp_entropy
    "${_transport_prefix}/lib/libeverest.a"
    "${_transport_prefix}/lib/libp256m.a"
    ${TILEFINCH_PSP_ZLIB_LIBRARY})

add_library(tilefinch_psp_crypto INTERFACE)
add_dependencies(tilefinch_psp_crypto tilefinch_psp_mbedtls)
target_include_directories(tilefinch_psp_crypto INTERFACE
    "${_transport_prefix}/include")
target_compile_definitions(tilefinch_psp_crypto INTERFACE
    MBEDTLS_USER_CONFIG_FILE="${_transport_mbedtls_config}")
target_link_libraries(tilefinch_psp_crypto INTERFACE
    "${_transport_prefix}/lib/libmbedcrypto.a"
    tilefinch_psp_entropy_mbedtls
    tilefinch_psp_entropy
    "${_transport_prefix}/lib/libeverest.a"
    "${_transport_prefix}/lib/libp256m.a")

set(TILEFINCH_PSP_TRANSPORT_LIBRARIES tilefinch_psp_transport)
set(TILEFINCH_PSP_CRYPTO_LIBRARIES tilefinch_psp_crypto)
set(TILEFINCH_PSP_TRANSPORT_DEPENDENCY tilefinch_psp_curl)
message(STATUS
    "PSP transport: project-owned curl 8.22.0 + Mbed TLS 3.6.7, HTTP/2=${TILEFINCH_PSP_HTTP2}")
