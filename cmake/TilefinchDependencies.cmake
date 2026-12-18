include(FetchContent)
find_program(PATCH_EXECUTABLE patch REQUIRED)

# A build tree can outlive dependency sources in another, pruned build tree.
# FetchContent and several dependencies cache both source overrides and paths
# derived from them. Drop only missing, project-local _deps paths; normal
# cache values and deliberate external overrides remain untouched.
function(tilefinch_forget_missing_dependency_cache_paths)
    get_cmake_property(cache_names CACHE_VARIABLES)
    foreach(cache_name IN LISTS cache_names)
        set(cache_value "${${cache_name}}")
        if(IS_ABSOLUTE "${cache_value}")
            string(FIND "${cache_value}"
                "${CMAKE_CURRENT_SOURCE_DIR}/" project_prefix)
            string(REGEX MATCH "^.*/_deps/[^/]+-src"
                dependency_source_root "${cache_value}")
            if(project_prefix EQUAL 0
               AND NOT "${dependency_source_root}" STREQUAL ""
               AND NOT EXISTS "${dependency_source_root}")
                message(WARNING
                    "Ignoring stale ${cache_name}=${cache_value}")
                unset(${cache_name} CACHE)
            endif()
        endif()
    endforeach()
endfunction()

tilefinch_forget_missing_dependency_cache_paths()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Host tools and tests share one engine image.  Building dependencies as PIC
# lets that image be a shared library on ELF platforms as well as macOS, so an
# engine-only edit does not force every small test executable to relink.  PSP
# remains entirely static and pays neither the code-size nor runtime cost.
if(NOT PSP)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(PSP)
    # Most engine sources intentionally contain several cohesive internal
    # functions in one translation unit. Let the PSP linker discard functions
    # and constants that are unreachable from the EBOOT without changing
    # source organization or runtime behavior. PSP ABI metadata is rooted by
    # the augmenting script because psp-fixup-imports discovers it after link.
    set(PSP_BROWSER_GC_KEEP_SCRIPT
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PspGcKeep.ld")
    # Keep compiler-expanded source locations deterministic and free of the
    # builder's home-directory layout. This covers Tilefinch plus dependencies
    # added through this CMake tree; the separately configured owned transport
    # repeats the same mapping in PspOwnedTransport.cmake.
    set(TILEFINCH_PSP_PREFIX_MAP_FLAGS
        "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
        "-fdebug-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
        "-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=/tilefinch/source"
        "-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build"
        "-fdebug-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build"
        "-fmacro-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/tilefinch/build")
    if(DEFINED ENV{PSPDEV} AND NOT "$ENV{PSPDEV}" STREQUAL "")
        list(APPEND TILEFINCH_PSP_PREFIX_MAP_FLAGS
            "-ffile-prefix-map=$ENV{PSPDEV}=/pspdev"
            "-fdebug-prefix-map=$ENV{PSPDEV}=/pspdev"
            "-fmacro-prefix-map=$ENV{PSPDEV}=/pspdev")
    endif()
    add_compile_options(
        -ffunction-sections -fdata-sections
        ${TILEFINCH_PSP_PREFIX_MAP_FLAGS})
    add_link_options(
        "LINKER:--gc-sections"
        "LINKER:-T,${PSP_BROWSER_GC_KEEP_SCRIPT}")
endif()

option(PSP_BROWSER_BUILD_TESTS "Build the Tilefinch test suite" ON)
option(PSP_BROWSER_BUILD_HOSTILE_PARSER_HARNESS
       "Build the deterministic sanitizer-oriented parser harness" OFF)
option(PSP_BROWSER_BUILD_JSC_SPIKE
       "Build the macOS-only JavaScriptCore diagnostic runner" OFF)
option(PSP_BROWSER_BUILD_HOST_MEDIA_LAB
       "Build the FFmpeg-backed host-only video playback lab" OFF)
option(PSP_BROWSER_ENABLE_HOST_MEDIA_AUDIO
       "Enable SDL audio output in the host media lab" ON)
option(PSP_BROWSER_DISABLE_TRACE
    "Compile out TILEFINCH_TRACE_* diagnostics (PSP profile)" OFF)
if(PSP)
    set(TILEFINCH_BOOTSTRAP_SOURCE_FALLBACK_DEFAULT OFF)
else()
    set(TILEFINCH_BOOTSTRAP_SOURCE_FALLBACK_DEFAULT ON)
endif()
option(PSP_BROWSER_EMBED_BOOTSTRAP_SOURCE_FALLBACK
    "Embed authored JavaScript bootstrap source for bytecode restore fallback"
    ${TILEFINCH_BOOTSTRAP_SOURCE_FALLBACK_DEFAULT})
option(PSP_BROWSER_ENABLE_LTO
    "Build the engine and frontends with link-time optimization" OFF)
option(PSP_BROWSER_COMPACT_LINK
    "Use selectively size-optimized linking for PSP browser builds" ${PSP})
option(PSP_BROWSER_ENABLE_GIF
       "Enable bounded first-frame GIF decoding" ON)
option(PSP_BROWSER_ENABLE_WEB_FONTS
       "Enable bounded page-provided WOFF/WOFF2 fonts through FreeType" ON)
option(PSP_BROWSER_ENABLE_HOST_WEBASSEMBLY
       "Enable the bounded WAMR-backed WebAssembly interpreter in host labs" ON)
option(PSP_BROWSER_ENABLE_PSP_VOICE
       "Build offline PocketSphinx push-to-talk input into the PSP EBOOT" ON)
option(PSP_BROWSER_SYSTEM_FREETYPE
       "Use a system FreeType (>= version floor) instead of the pinned vendored build" OFF)
option(PSP_BROWSER_USE_COMPILER_CACHE
       "Use ccache or sccache when one is available" ON)
option(TILEFINCH_PROFILE_LAYOUT_FLOW
    "Enable intrusive exclusive layout-flow timers in PSP validation builds" OFF)
# The unlocked Budget ledger has exactly one owning thread. Host test builds
# assert that rule on every ledger mutation. The PSP is where the worker
# threads actually exist, so a PSP build may opt in for a PPSSPP or device
# qualification run; it stays off by default there because a thread-identity
# syscall per allocation distorts the timing validation builds measure.
if(PSP_BROWSER_BUILD_TESTS AND NOT PSP)
    set(tilefinch_owner_checks_default ON)
else()
    set(tilefinch_owner_checks_default OFF)
endif()
option(TILEFINCH_OWNER_CHECKS
       "Report (and on the host abort) when a Budget is mutated by a thread that does not own it"
       ${tilefinch_owner_checks_default})
option(TILEFINCH_PSP_VALIDATION_LOG
       "Enable PSP stdout validation, Memory Stick logs/crash journal, and the logging watchdog (slow; intended only for diagnostic builds)" OFF)
option(TILEFINCH_PSP_MEDIA_PICTURE_TRACE
       "Emit per-picture PSP media traces in validation builds (large; aggregate telemetry remains available when disabled)" OFF)
option(TILEFINCH_PSP_COMPILER_HARDENING
       "Build PSP C sources with stack-protector-strong and newlib fortification (candidate until device-qualified)" OFF)
if(TILEFINCH_PSP_COMPILER_HARDENING)
    if(NOT PSP)
        message(FATAL_ERROR
            "TILEFINCH_PSP_COMPILER_HARDENING is meaningful only for PSP builds")
    endif()

    include(CheckCCompilerFlag)
    check_c_compiler_flag(-fstack-protector-strong
        TILEFINCH_PSP_HAS_STACK_PROTECTOR_STRONG)
    if(NOT TILEFINCH_PSP_HAS_STACK_PROTECTOR_STRONG)
        message(FATAL_ERROR
            "The selected PSP compiler does not support -fstack-protector-strong")
    endif()

    include(CheckCSourceCompiles)
    set(_tilefinch_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
    set(CMAKE_REQUIRED_FLAGS
        "${CMAKE_REQUIRED_FLAGS} -O2 -D_FORTIFY_SOURCE=2")
    check_c_source_compiles(
        "#include <string.h>
         #if !defined(__SSP_FORTIFY_LEVEL) || __SSP_FORTIFY_LEVEL < 2
         #error newlib fortification level 2 is unavailable
         #endif
         int main(void) { char out[8]; return (int) sizeof(strcpy(out, \"ok\")); }"
        TILEFINCH_PSP_HAS_FORTIFY_LEVEL_2)
    set(CMAKE_REQUIRED_FLAGS "${_tilefinch_saved_required_flags}")
    unset(_tilefinch_saved_required_flags)
    if(NOT TILEFINCH_PSP_HAS_FORTIFY_LEVEL_2)
        message(FATAL_ERROR
            "The selected PSP libc/compiler cannot provide _FORTIFY_SOURCE=2")
    endif()

    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C>:-fstack-protector-strong>")
    add_compile_definitions(_FORTIFY_SOURCE=2)
    message(STATUS
        "PSP compiler-hardening candidate: stack-protector-strong + fortify level 2")
endif()
if(PSP)
    set(TILEFINCH_STRIP_RELEASE_EBOOT_DEFAULT ON)
else()
    set(TILEFINCH_STRIP_RELEASE_EBOOT_DEFAULT OFF)
endif()
option(TILEFINCH_STRIP_RELEASE_EBOOT
       "Strip the packaged PSP EBOOT while retaining an unstripped ELF sidecar"
       ${TILEFINCH_STRIP_RELEASE_EBOOT_DEFAULT})
option(PSP_BROWSER_CURL_STUB
       "On PSP, satisfy fetch.c's curl references with a no-op stub instead of linking the SDK libcurl stack (hermetic replay only)" OFF)
if(PSP AND NOT TILEFINCH_PSP_VALIDATION_LOG AND NOT PSP_BROWSER_CURL_STUB)
    set(tilefinch_fetch_trace_default OFF)
else()
    set(tilefinch_fetch_trace_default ON)
endif()
option(PSP_BROWSER_ENABLE_FETCH_TRACE
    "Include HTTP capture/replay (host labs, validation and hermetic replay builds)"
    ${tilefinch_fetch_trace_default})
include(cmake/PspOwnedTransport.cmake)
set(PSP_BROWSER_PSP_CA_BUNDLE
    "${CMAKE_CURRENT_SOURCE_DIR}/certs/roots.pem" CACHE FILEPATH
    "PEM trust bundle staged beside a real-network PSP browser EBOOT")
option(PSP_BROWSER_JS_EXECUTION_PROFILE
       "Collect bounded QuickJS opcode, function, and PC hot spots" OFF)
option(PSP_BROWSER_JS_PROPERTY_FAULT_TRACE
       "Trace bounded null/undefined QuickJS property reads (lab diagnostics only)" OFF)
option(PSP_BROWSER_JS_CALL_COUNTS
       "Count calls per QuickJS function for the JS profiler's calls table (dev builds)" OFF)
option(PSP_BROWSER_JS_OP_COUNTS
       "Count QuickJS calls, dispatched opcodes, and float64 values for the tilefinch-work record (count builds: never time them)" OFF)
option(PSP_BROWSER_QUICKJS_CAPTURE_GETTER_FASTPATH
       "Inline trivial Bellard QuickJS getters that return one captured value" ON)
option(PSP_BROWSER_QUICKJS_FUNCTION_RECYCLE
       "Recycle bounded Bellard QuickJS function-object storage" ON)
option(PSP_BROWSER_QUICKJS_PORTABLE_REGION
       "Enable the bounded architecture-neutral QuickJS region tier" ON)
option(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY
       "Pack dense arrays of one-character Latin-1 strings" ON)
set(PSP_BROWSER_VENDOR_DIR "" CACHE PATH "Optional offline directory of dependency sources (lexbor/, stb/, ...)")
set(PSP_BROWSER_WAMR_SOURCE_DIR "" CACHE PATH
    "Optional prepared WAMR 2.4.5 source tree for bounded WebAssembly")
set(PSP_BROWSER_CURL_IMPERSONATE_LIBRARY "" CACHE FILEPATH
    "Optional lab-only libcurl-impersonate library")
set(PSP_BROWSER_CURL_IMPERSONATE_TARGET "safari184_ios" CACHE STRING
    "curl-impersonate browser transport profile")
set(PSP_BROWSER_TRANSPORT_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/fetch.c" CACHE FILEPATH
    "Transport backend implementing the bounded tilefinch/fetch.h contract")
set(PSP_BROWSER_LEXBOR_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-partial-document-destroy.patch")
set(PSP_BROWSER_LEXBOR_FOSTER_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-foster-parent-insertion-events.patch")
set(PSP_BROWSER_LEXBOR_TOKENIZER_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-compact-tokenizer-storage.patch")
set(PSP_BROWSER_LEXBOR_DOCTYPE_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-share-doctype-identifiers.patch")
set(PSP_BROWSER_LEXBOR_TEXT_END_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-share-text-end-tags.patch")
set(PSP_BROWSER_LEXBOR_MRAW_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-mraw-shrink-offset.patch")
set(PSP_BROWSER_LEXBOR_FRAGMENT_CLONE_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-fragment-clone-storage.patch")
set(PSP_BROWSER_LEXBOR_PARSER_REFUSAL_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-parser-init-refusal.patch")
set(PSP_BROWSER_LEXBOR_STATIC_TABLES_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-compact-static-tables.patch")
set(PSP_BROWSER_LEXBOR_ATTRIBUTE_LIFETIME_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-attribute-value-lifetime.patch")
set(PSP_BROWSER_LEXBOR_MRAW_ADOPT_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/lexbor-v3.0.0-mraw-adopt.patch")
set(PSP_BROWSER_STB_JPEG_SCALE_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/stb-31c1ad37-jpeg-scaled-idct.patch")
set(PSP_BROWSER_STB_TRUETYPE_REFUSAL_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/stb-31c1ad37-truetype-allocation-refusal.patch")
set(PSP_BROWSER_WEBP_ALPHA_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/libwebp-v1.6.0-byte-alpha-history.patch")
set(PSP_BROWSER_WEBP_ALPHA_FRAME_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/libwebp-v1.6.0-remove-unused-alpha-frame.patch")
set(PSP_BROWSER_NANOSVG_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-bounded-fixed-edges.patch")
set(PSP_BROWSER_NANOSVG_GEOMETRY_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-hostile-geometry.patch")
set(PSP_BROWSER_NANOSVG_DIVISIONS_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-bounded-curve-divisions.patch")
set(PSP_BROWSER_NANOSVG_ALLOCATION_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-allocation-growth.patch")
set(PSP_BROWSER_NANOSVG_COVERAGE_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-coverage-hooks.patch")
set(PSP_BROWSER_NANOSVG_NUMBER_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-float-number-parse.patch")
set(PSP_BROWSER_NANOSVG_ROWS_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-raster-row-bounds.patch")
set(PSP_BROWSER_NANOSVG_STYLE_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-style-declaration-end.patch")
set(PSP_BROWSER_NANOSVG_COLOR_PATCH
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-css-paint-color.patch")
set(PSP_BROWSER_POCKETSPHINX_SOURCE_DIR "" CACHE PATH
    "Optional prepared PocketSphinx 5.1.1 source tree for PSP voice input")
option(PSP_BROWSER_PACKED_VOICE_LEXICON
    "Pack immutable PSP voice dictionary storage into bounded arenas" ON)
option(PSP_BROWSER_COMPACT_FIXED_VOICE
    "Use exact streamed/precompiled structures for fixed PSP voice models" ON)
set(TILEFINCH_VOICE_SENDUMP_ROWS 384)
set(TILEFINCH_VOICE_SENDUMP_ROW_BYTES 5126)
set(PSP_BROWSER_APPLY_PATCH_SCRIPT
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake")
# Every patch is a configure input, so editing one reapplies it in each
# existing tree (cmake/apply_patch.cmake replaces the version applied there).
file(GLOB tilefinch_dependency_patches
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/pocketsphinx/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${tilefinch_dependency_patches}
    "${PSP_BROWSER_APPLY_PATCH_SCRIPT}")

include(cmake/PspVoice.cmake)
tilefinch_configure_psp_voice()

option(TILEFINCH_LIBRARY_CURL "Include the built-in curl network backend in libtilefinch" ON)
set(PSP_BROWSER_LIBCURL_TRANSPORT OFF)
if(PSP_BROWSER_TRANSPORT_SOURCE STREQUAL
   "${CMAKE_CURRENT_SOURCE_DIR}/src/fetch.c")
    set(PSP_BROWSER_LIBCURL_TRANSPORT ON)
    if(TILEFINCH_LIBRARY_ONLY AND NOT TILEFINCH_LIBRARY_CURL)
        find_path(TILEFINCH_CURL_HEADERS curl/curl.h REQUIRED)
    elseif(NOT PSP)
        find_package(CURL 7.85 REQUIRED)
    endif()
endif()

set(PSP_BROWSER_FREETYPE_AVAILABLE OFF)
set(PSP_BROWSER_WEB_FONT_FREETYPE_MINIMUM_VERSION "2.14.3")
if(PSP_BROWSER_ENABLE_WEB_FONTS)
    if(PSP_BROWSER_SYSTEM_FREETYPE)
        # Explicit opt-in to a system FreeType.  Page fonts are hostile network
        # input, so we still gate on the minimum version: do not silently expose
        # them to an older system FreeType merely because it can render the
        # format.  The *_FOUND result is what proves the requested minimum was
        # satisfied; target existence alone must not bypass that gate.
        find_package(Freetype ${PSP_BROWSER_WEB_FONT_FREETYPE_MINIMUM_VERSION}
                     QUIET)
        if(Freetype_FOUND OR FREETYPE_FOUND)
            set(PSP_BROWSER_FREETYPE_AVAILABLE ON)
            message(STATUS "Bounded webfonts: system FreeType enabled")
        else()
            message(STATUS
                "Bounded webfonts: disabled (system FreeType >= ${PSP_BROWSER_WEB_FONT_FREETYPE_MINIMUM_VERSION} was not found)")
        endif()
    else()
        # Default: build the pinned vendored FreeType from source for BOTH the
        # host and the PSP with an identical minimal module set.  A pinned
        # vendored build is a stronger guarantee than a system-version floor —
        # it makes host and device glyph rasters bit-comparable — so no version
        # gate is needed here; the pin is the floor.
        include(cmake/freetype_vendored.cmake)
        if(TARGET freetype)
            set(PSP_BROWSER_FREETYPE_AVAILABLE ON)
            message(STATUS
                "Bounded webfonts: vendored FreeType ${PSP_BROWSER_WEB_FONT_FREETYPE_MINIMUM_VERSION} enabled")
        else()
            message(FATAL_ERROR
                "Bounded webfonts requested but the vendored FreeType target was not created")
        endif()
    endif()
endif()

if(PSP_BROWSER_USE_COMPILER_CACHE AND NOT CMAKE_C_COMPILER_LAUNCHER)
    find_program(PSP_BROWSER_COMPILER_CACHE NAMES ccache sccache NO_CACHE)
    if(PSP_BROWSER_COMPILER_CACHE)
        set(CMAKE_C_COMPILER_LAUNCHER "${PSP_BROWSER_COMPILER_CACHE}")
        message(STATUS "Compiler cache: ${PSP_BROWSER_COMPILER_CACHE}")
    endif()
endif()

set(LEXBOR_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_UTILS OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(LEXBOR_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)

set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)

if(PSP_BROWSER_VENDOR_DIR AND EXISTS "${PSP_BROWSER_VENDOR_DIR}/lexbor/CMakeLists.txt")
    set(PSP_BROWSER_LEXBOR_SOURCE_DIR "${PSP_BROWSER_VENDOR_DIR}/lexbor")
    set(PSP_BROWSER_LEXBOR_NEEDS_ADD_SUBDIRECTORY ON)
else()
    FetchContent_Declare(
        lexbor
        URL https://github.com/lexbor/lexbor/archive/refs/tags/v3.0.0.tar.gz
        URL_HASH SHA256=eafaa79ef9871f0bbb1978eda8677d184f7ecdcaa203d7cd25b3f86e32c014c2
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(lexbor)
    set(PSP_BROWSER_LEXBOR_SOURCE_DIR "${lexbor_SOURCE_DIR}")
    set(PSP_BROWSER_LEXBOR_NEEDS_ADD_SUBDIRECTORY OFF)
endif()
foreach(lexbor_patch IN ITEMS
        "${PSP_BROWSER_LEXBOR_PATCH}" "${PSP_BROWSER_LEXBOR_FOSTER_PATCH}"
        "${PSP_BROWSER_LEXBOR_TOKENIZER_PATCH}"
        "${PSP_BROWSER_LEXBOR_DOCTYPE_PATCH}"
        "${PSP_BROWSER_LEXBOR_TEXT_END_PATCH}"
        "${PSP_BROWSER_LEXBOR_MRAW_PATCH}"
        "${PSP_BROWSER_LEXBOR_FRAGMENT_CLONE_PATCH}"
        "${PSP_BROWSER_LEXBOR_PARSER_REFUSAL_PATCH}"
        "${PSP_BROWSER_LEXBOR_STATIC_TABLES_PATCH}"
        "${PSP_BROWSER_LEXBOR_ATTRIBUTE_LIFETIME_PATCH}"
        "${PSP_BROWSER_LEXBOR_MRAW_ADOPT_PATCH}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DPATCH_SOURCE_DIR=${PSP_BROWSER_LEXBOR_SOURCE_DIR}
            -DPATCH_FILE=${lexbor_patch}
            -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
            -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
        RESULT_VARIABLE lexbor_patch_result)
    if(NOT lexbor_patch_result EQUAL 0)
        message(FATAL_ERROR "Could not prepare the Lexbor source")
    endif()
endforeach()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(TILEFINCH_LEXBOR_TABLE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/lexbor-tables")
file(GLOB lexbor_interface_table_inputs CONFIGURE_DEPENDS
    "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor/html/interfaces/*_element.c"
    "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor/html/interfaces/*_element.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${lexbor_interface_table_inputs}
    "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor/html/interfaces/element.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/compact_lexbor_tables.py"
    "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor/html/tokenizer/res.h"
    "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor/html/interface_res.h")
execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/compact_lexbor_tables.py"
    --source "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor"
    --output "${TILEFINCH_LEXBOR_TABLE_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)
if(PSP_BROWSER_LEXBOR_NEEDS_ADD_SUBDIRECTORY)
    add_subdirectory("${PSP_BROWSER_LEXBOR_SOURCE_DIR}"
                     "${CMAKE_BINARY_DIR}/_deps/lexbor-build"
                     EXCLUDE_FROM_ALL)
endif()
target_include_directories(lexbor_static PRIVATE "${TILEFINCH_LEXBOR_TABLE_DIR}")

if(PSP AND TARGET lexbor_static)
    # The lexbor posix port config hard-codes -fPIC, which psp-gcc rejects
    # for -mabi=eabi; a later -fno-pic wins on the command line.
    target_compile_options(lexbor_static PRIVATE -fno-pic)
endif()

# The engine is vendored: third_party/quickjs is upstream Bellard QuickJS
# at commit 04be246 with this repository's patch stack already applied
# (see third_party/quickjs/README.md for the list). Nothing is fetched
# and nothing is patched for an ordinary build. One gate remains: the
# vendored quickjs.c/quickjs.h must match the pinned fingerprints below,
# so an accidental edit, a stale copy, or a half-merged change fails
# configure loudly instead of shipping. An intentional engine change
# updates the two pins in the same commit.
set(tilefinch_quickjs_vendor_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/quickjs")
set(tilefinch_quickjs_vendor_c_sha256
        "6733dbd1c866ec938bb2d53e0864941ae02da0b9ae66623cbdfb2d64007828c7")
set(tilefinch_quickjs_vendor_h_sha256
        "62f993546406c13923c5327e6d6f8e56c9886dd39121254013641344af8eb254")
file(SHA256 "${tilefinch_quickjs_vendor_dir}/quickjs.c" tilefinch_quickjs_c_sha256)
file(SHA256 "${tilefinch_quickjs_vendor_dir}/quickjs.h" tilefinch_quickjs_h_sha256)
if(NOT tilefinch_quickjs_c_sha256 STREQUAL tilefinch_quickjs_vendor_c_sha256
   OR NOT tilefinch_quickjs_h_sha256 STREQUAL tilefinch_quickjs_vendor_h_sha256)
    message(FATAL_ERROR
        "third_party/quickjs does not match its pinned fingerprint "
        "(quickjs.c ${tilefinch_quickjs_c_sha256}, quickjs.h "
        "${tilefinch_quickjs_h_sha256}). If this engine change is "
        "intentional, update tilefinch_quickjs_vendor_c_sha256 and "
        "tilefinch_quickjs_vendor_h_sha256 in cmake/TilefinchDependencies.cmake "
        "in the same commit; otherwise restore the vendored files.")
endif()
# The other engine sources whose change can alter compiled bytecode:
# regexp literals are compiled at parse time and lre_compile's output is
# serialized into every cached script (classic, module, Memory Stick
# tier); the atom and opcode tables and the number parser shape every
# record too. They are pinned as one fingerprint and folded into
# TILEFINCH_QUICKJS_ENGINE_ID below, which keys the persistent tier.
set(tilefinch_quickjs_bytecode_sources
    quickjs-atom.h quickjs-opcode.h libregexp.c libregexp.h
    libregexp-opcode.h libunicode.c libunicode.h libunicode-table.h
    dtoa.c dtoa.h cutils.h)
set(tilefinch_quickjs_vendor_bytecode_sources_sha256
    "ab61d60fe24836e3a8b9c491709fba5b8796850edb98b6dd88d44ba032618487")
set(tilefinch_quickjs_bytecode_source_hashes "")
foreach(source IN LISTS tilefinch_quickjs_bytecode_sources)
    file(SHA256 "${tilefinch_quickjs_vendor_dir}/${source}"
         tilefinch_quickjs_source_sha256)
    string(APPEND tilefinch_quickjs_bytecode_source_hashes
           "${source} ${tilefinch_quickjs_source_sha256}\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${tilefinch_quickjs_vendor_dir}/${source}")
endforeach()
string(SHA256 tilefinch_quickjs_bytecode_sources_sha256
       "${tilefinch_quickjs_bytecode_source_hashes}")
if(NOT tilefinch_quickjs_bytecode_sources_sha256 STREQUAL
       tilefinch_quickjs_vendor_bytecode_sources_sha256)
    message(FATAL_ERROR
        "third_party/quickjs's regexp, unicode, atom, opcode and dtoa "
        "sources do not match their pinned fingerprint "
        "(${tilefinch_quickjs_bytecode_sources_sha256}). If this engine "
        "change is intentional, update "
        "tilefinch_quickjs_vendor_bytecode_sources_sha256 in "
        "cmake/TilefinchDependencies.cmake in the same commit; otherwise "
        "restore the vendored files.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${tilefinch_quickjs_vendor_dir}/quickjs.c"
    "${tilefinch_quickjs_vendor_dir}/quickjs.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-host-get-code-for-eval.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-near-limit-array-growth.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-array-length-shrink.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-byte-array.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-array-repack.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-native-string-gc.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-property-fault-trace.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-external-source.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-line-tables.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-interface-snapshot.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-class-field-position.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-backtrace-pending-exception.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-weak-reference-cap.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-map-computed-insert.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-author-code-running.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-size-regions.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-atomics-no-block.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-bootstrap-unused-locals.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-engine-bounds.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-engine-bounds-compact.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-weak-map-ephemerons.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-map-set.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-weak-map-set.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-collection-reclaim.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-closure-creation.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-eager-iife.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-deferred-module-write.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-preparse-fast-skip.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-preparse-coverage.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-skip-parens-fast.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-preparse-lex-fast.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-function-def.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/bellard-quickjs-04be246-compact-function-bytecode.patch")
set(quickjs_SOURCE_DIR "${tilefinch_quickjs_vendor_dir}")
# Lab variants (a capture-getter control, compact character/byte-array
# control, the property-fault trace) are the only remaining patch users.
# They never touch the vendored tree: the two engine files are copied
# into the binary directory, the default stack above the shared bounded
# baseline is reversed and re-applied with the variant's choices, and the
# result must match a pinned fingerprint computed for that combination.
if(NOT PSP_BROWSER_QUICKJS_CAPTURE_GETTER_FASTPATH
   OR NOT PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY
   OR PSP_BROWSER_JS_PROPERTY_FAULT_TRACE)
    set(tilefinch_quickjs_variant_dir "${CMAKE_CURRENT_BINARY_DIR}/quickjs-variant")
    set(tilefinch_quickjs_patches "${CMAKE_CURRENT_SOURCE_DIR}/patches")
    set(tilefinch_quickjs_variant_key
        "${PSP_BROWSER_QUICKJS_CAPTURE_GETTER_FASTPATH}-${PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY}-${PSP_BROWSER_JS_PROPERTY_FAULT_TRACE}")
    # capture-getter, compact-char-array, property-fault-trace -> quickjs.c
    set(tilefinch_quickjs_variant_ON-OFF-OFF
        "bd5b0def80fb81b67688e89854cc14d8d161aca895ef429390642c4a3da51ad3")
    set(tilefinch_quickjs_variant_ON-ON-ON
        "b6209a2d4ff4eede555eab39398512f9ce4370e920896947292e13fd8c8dbc26")
    set(tilefinch_quickjs_variant_ON-OFF-ON
        "f001ea27d5e27915f445446d7cca70a87082f3e6f8609bf394999db09ff7b26e")
    set(tilefinch_quickjs_variant_OFF-ON-OFF
        "a5504f4de464977aff206b982d7a6584a22784044dc6cbb224839cdeddec511f")
    set(tilefinch_quickjs_variant_OFF-ON-ON
        "4eb458ddc6db2b6c7f959c50bf1491e4a0df82f074e4fd340bcf25daf4e48e97")
    set(tilefinch_quickjs_variant_OFF-OFF-OFF
        "bb6373f56595120f58d637868a6e526f6cc3e695247932791a3ddbd328b6bee9")
    set(tilefinch_quickjs_variant_OFF-OFF-ON
        "7dfec4d3a2332e6150f6d3c7e4473c846b23d4a1695992d82dc4cfc11fc047db")
    if(NOT DEFINED tilefinch_quickjs_variant_${tilefinch_quickjs_variant_key})
        message(FATAL_ERROR
            "No pinned QuickJS variant for capture-getter/compact/property-fault "
            "= ${tilefinch_quickjs_variant_key}")
    endif()
    set(tilefinch_quickjs_variant_expected
        "${tilefinch_quickjs_variant_${tilefinch_quickjs_variant_key}}")
    set(tilefinch_quickjs_variant_ready OFF)
    if(EXISTS "${tilefinch_quickjs_variant_dir}/quickjs.c"
       AND EXISTS "${tilefinch_quickjs_variant_dir}/quickjs.h")
        file(SHA256 "${tilefinch_quickjs_variant_dir}/quickjs.c"
             tilefinch_quickjs_variant_present)
        file(SHA256 "${tilefinch_quickjs_variant_dir}/quickjs.h"
             tilefinch_quickjs_variant_header)
        if(tilefinch_quickjs_variant_present STREQUAL tilefinch_quickjs_variant_expected
           AND tilefinch_quickjs_variant_header STREQUAL tilefinch_quickjs_vendor_h_sha256)
            set(tilefinch_quickjs_variant_ready ON)
        endif()
    endif()
    if(NOT tilefinch_quickjs_variant_ready)
        file(REMOVE_RECURSE "${tilefinch_quickjs_variant_dir}")
        file(MAKE_DIRECTORY "${tilefinch_quickjs_variant_dir}")
        foreach(source quickjs.c quickjs.h)
            file(COPY_FILE "${tilefinch_quickjs_vendor_dir}/${source}"
                 "${tilefinch_quickjs_variant_dir}/${source}")
        endforeach()
        # Reverse the default stack above the shared bounded baseline.
        foreach(layer
                compact-function-bytecode
                compact-function-def
                preparse-lex-fast
                skip-parens-fast
                preparse-coverage
                preparse-fast-skip
                deferred-module-write
                eager-iife
                closure-creation
                compact-collection-reclaim
                compact-weak-map-set
                compact-map-set
                weak-map-ephemerons
                engine-bounds-compact engine-bounds bootstrap-unused-locals
                atomics-no-block
                size-regions
                author-code-running
                map-computed-insert
                weak-reference-cap
                backtrace-pending-exception
                class-field-position
                interface-snapshot
                compact-line-tables
                allocation-safety
                external-source
                json-direct
                heap-detail
                float-array-indexed-store
                native-string-gc
                compact-array-repack
                compact-byte-array
                array-length-shrink
                near-limit-array-growth
                host-get-code-for-eval
                repeat-rope-eval-scan
                compact-char-array-cow compact-char-array
                single-char-string-buffer repeat-rope-eval latin1-string
                scope-oom retired-async-state realm-retirement
                dynamic-code-policy capture-getter-fastpath)
            execute_process(COMMAND "${PATCH_EXECUTABLE}" --force --silent -R -p1
                -i "${tilefinch_quickjs_patches}/bellard-quickjs-04be246-${layer}.patch"
                WORKING_DIRECTORY "${tilefinch_quickjs_variant_dir}"
                COMMAND_ERROR_IS_FATAL ANY)
        endforeach()
        file(SHA256 "${tilefinch_quickjs_variant_dir}/quickjs.c"
             tilefinch_quickjs_variant_baseline)
        if(NOT tilefinch_quickjs_variant_baseline STREQUAL
               "4a6afa679efb18eac8f848e4ce28c0697b373a3b94f357b22e1db1110da24890")
            message(FATAL_ERROR
                "Reversing the QuickJS default stack reached "
                "${tilefinch_quickjs_variant_baseline}, not the pinned "
                "bounded baseline")
        endif()
        set(tilefinch_quickjs_forward)
        if(PSP_BROWSER_JS_PROPERTY_FAULT_TRACE)
            list(APPEND tilefinch_quickjs_forward property-fault-trace)
        endif()
        if(PSP_BROWSER_QUICKJS_CAPTURE_GETTER_FASTPATH)
            list(APPEND tilefinch_quickjs_forward capture-getter-fastpath)
        endif()
        list(APPEND tilefinch_quickjs_forward
            dynamic-code-policy realm-retirement retired-async-state scope-oom
            latin1-string repeat-rope-eval single-char-string-buffer)
        if(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY)
            list(APPEND tilefinch_quickjs_forward
                compact-char-array compact-char-array-cow)
        endif()
        list(APPEND tilefinch_quickjs_forward repeat-rope-eval-scan
            host-get-code-for-eval near-limit-array-growth
            array-length-shrink)
        if(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY)
            list(APPEND tilefinch_quickjs_forward
                compact-byte-array compact-array-repack)
        endif()
        list(APPEND tilefinch_quickjs_forward native-string-gc
            float-array-indexed-store heap-detail json-direct external-source)
        if(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY)
            list(APPEND tilefinch_quickjs_forward allocation-safety)
        else()
            list(APPEND tilefinch_quickjs_forward allocation-safety-ordinary)
        endif()
        list(APPEND tilefinch_quickjs_forward compact-line-tables
            interface-snapshot class-field-position
            backtrace-pending-exception weak-reference-cap map-computed-insert
            author-code-running size-regions atomics-no-block
            bootstrap-unused-locals engine-bounds)
        if(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY)
            list(APPEND tilefinch_quickjs_forward engine-bounds-compact)
        endif()
        list(APPEND tilefinch_quickjs_forward weak-map-ephemerons compact-map-set
            compact-weak-map-set compact-collection-reclaim closure-creation
            eager-iife deferred-module-write preparse-fast-skip
            preparse-coverage skip-parens-fast preparse-lex-fast
            compact-function-def compact-function-bytecode)
        foreach(layer IN LISTS tilefinch_quickjs_forward)
            execute_process(COMMAND "${PATCH_EXECUTABLE}" --force --forward --silent -p1
                -i "${tilefinch_quickjs_patches}/bellard-quickjs-04be246-${layer}.patch"
                WORKING_DIRECTORY "${tilefinch_quickjs_variant_dir}"
                COMMAND_ERROR_IS_FATAL ANY)
        endforeach()
        file(SHA256 "${tilefinch_quickjs_variant_dir}/quickjs.c"
             tilefinch_quickjs_variant_result)
        if(NOT tilefinch_quickjs_variant_result STREQUAL tilefinch_quickjs_variant_expected)
            message(FATAL_ERROR
                "QuickJS variant ${tilefinch_quickjs_variant_key} produced "
                "${tilefinch_quickjs_variant_result}, not the pinned "
                "${tilefinch_quickjs_variant_expected}")
        endif()
    endif()
    foreach(source quickjs-atom.h quickjs-opcode.h cutils.c cutils.h dtoa.c dtoa.h
            libregexp.c libregexp.h libregexp-opcode.h libunicode.c libunicode.h
            libunicode-table.h list.h)
        # Compilers see the binary-directory copy, so a vendor edit must
        # first trigger configure to refresh it before dependency checks.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${tilefinch_quickjs_vendor_dir}/${source}")
        file(COPY_FILE "${tilefinch_quickjs_vendor_dir}/${source}"
             "${tilefinch_quickjs_variant_dir}/${source}" ONLY_IF_DIFFERENT)
    endforeach()
    set(quickjs_SOURCE_DIR "${tilefinch_quickjs_variant_dir}")
endif()
set(TILEFINCH_QUICKJS_COMPILE_SOURCE_DIR "${quickjs_SOURCE_DIR}"
    CACHE INTERNAL "Actual Bellard engine source selected for this build" FORCE)
# Persistent bytecode is valid only for the engine that wrote it: key it
# by the exact interpreter source compiled here and the pinned sources
# whose output it serializes (regexp programs, atoms, opcodes).
file(SHA256 "${quickjs_SOURCE_DIR}/quickjs.c" tilefinch_quickjs_engine_sha256)
string(SHA256 tilefinch_quickjs_engine_sha256
       "${tilefinch_quickjs_engine_sha256} ${tilefinch_quickjs_bytecode_sources_sha256}")
string(SUBSTRING "${tilefinch_quickjs_engine_sha256}" 0 16
    tilefinch_quickjs_engine_id)
set(TILEFINCH_QUICKJS_ENGINE_ID "${tilefinch_quickjs_engine_id}"
    CACHE INTERNAL "Fingerprint of the compiled QuickJS source" FORCE)
add_library(qjs STATIC
    "${quickjs_SOURCE_DIR}/quickjs.c"
    "${quickjs_SOURCE_DIR}/dtoa.c"
    "${quickjs_SOURCE_DIR}/libregexp.c"
    "${quickjs_SOURCE_DIR}/libunicode.c"
    "${quickjs_SOURCE_DIR}/cutils.c")
target_include_directories(qjs SYSTEM PUBLIC "${quickjs_SOURCE_DIR}")
target_compile_definitions(qjs PRIVATE
    _GNU_SOURCE CONFIG_VERSION="2026-06-04")
target_compile_definitions(qjs PUBLIC
    TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY=1)
option(PSP_BROWSER_EXECUTION_CENSUS
    "Compile validation-only interpreter census hooks (disable for a clean timing control)" ON)
if(NOT PSP OR (TILEFINCH_PSP_VALIDATION_LOG AND PSP_BROWSER_EXECUTION_CENSUS))
    # Heap composition walk (JS_ComputeMemoryDetail): the host lab's
    # TILEFINCH_TRACE_JS_HEAP_DETAIL census, and a PSP validation build's
    # report-time census (boot.cfg validation_js_heap_detail=1). The
    # shipping PSP image never compiles it, and neither does a PGO
    # training build (PSP_BROWSER_EXECUTION_CENSUS=OFF): its definition is
    # part of the profile fingerprint, which must match shipping.
    target_compile_definitions(qjs PUBLIC CONFIG_TILEFINCH_HEAP_DETAIL=1)
endif()
if(NOT PSP OR (TILEFINCH_PSP_VALIDATION_LOG AND PSP_BROWSER_EXECUTION_CENSUS))
    target_compile_definitions(qjs PUBLIC CONFIG_TILEFINCH_EXECUTION_CENSUS=1)
    option(PSP_BROWSER_JS_REFCOUNT_CENSUS "Count-only value retain/release diagnostic; timings are not comparable" OFF)
    if(PSP_BROWSER_JS_REFCOUNT_CENSUS)
        target_compile_definitions(qjs PUBLIC CONFIG_TILEFINCH_REFCOUNT_CENSUS=1)
    endif()
endif()
if(NOT PSP)
    # Deterministic host proof that repeated-string eval skips shared rope
    # nodes while preserving its logical interrupt accounting; the
    # collector's weak-record visit count, which bounds ephemeron work;
    # and JS_CompileLazyFunctions, which the lazy-function tests use to
    # compile every deferred body of a script.
    target_compile_definitions(qjs PUBLIC
        CONFIG_TILEFINCH_EVAL_ROPE_TEST=1
        CONFIG_TILEFINCH_LAZY_TOOLS=1)
endif()
target_compile_options(qjs PRIVATE -funsigned-char -fwrapv)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The pinned VM uses INT_MAX and CHAR_BIT. glibc's other VM headers do
    # not pull in their declaration; leave the vendored source and its
    # PSP PGO/cache fingerprint unchanged for this build-only adaptation.
    target_compile_options(qjs PRIVATE -include limits.h)
    # The standalone bootstrap generator links the VM directly. On Linux
    # its math functions are not provided by libc as they are on macOS.
    target_link_libraries(qjs PUBLIC m)
endif()
if(PSP)
    # The PSP presets are MinSizeRel (-Os); the JavaScript engine alone
    # is built at -O2 (it follows the build type's flags, so it wins).
    # Device, chatgpt-ask offline replay: first usable input -3.2 s,
    # first answer -6.5 s, module compile 8.29 -> 7.43 s; the device
    # kernel bench runs most kernels at 0.6-0.9x the -Os time. Cost
    # ~270 KB of .text (user-approved; the ratchets below include it).
    target_compile_options(qjs PRIVATE -O2)
    # libunicode.c (case conversion, normalization and character classes)
    # stays at -Os. Case conversion and the /i matcher call into it per
    # character, but the ASCII branch at the top of lre_case_conv and
    # lre_canonicalize compiles to the same few instructions at either
    # level; -Os saves on the non-ASCII paths. A source's options follow
    # its target's, so this -Os wins (4.4 KB of .text). Cold regions
    # inside quickjs.c and libregexp.c are -Os by pragma
    # (third_party/quickjs/README.md).
    set_source_files_properties("${quickjs_SOURCE_DIR}/libunicode.c"
        PROPERTIES COMPILE_OPTIONS -Os)
endif()
set_target_properties(qjs PROPERTIES C_EXTENSIONS ON)
if(PSP)
    # newlib PSP accommodations, confined to the vendored VM:
    # malloc_usable_size is declared in <malloc.h> (not <stdlib.h>);
    # struct tm has no gmtoff member, so the single tm_gmtoff read
    # becomes a constant-zero expression (UTC, deterministic); and
    # newlib's int32_t is `long int`, so GCC 15's pointer-type hard
    # error relaxes to the warning it was before (identical 32-bit
    # representation on this ABI).
    target_compile_options(qjs PRIVATE
        -include malloc.h
        "-Dtm_gmtoff=tm_isdst * 0"
        -Wno-error=incompatible-pointer-types)
endif()
if(PSP_BROWSER_JS_EXECUTION_PROFILE)
    target_compile_definitions(qjs PUBLIC CONFIG_EXECUTION_PROFILE=1)
endif()
if(PSP_BROWSER_JS_PROPERTY_FAULT_TRACE)
    target_compile_definitions(qjs PUBLIC CONFIG_PROPERTY_FAULT_TRACE=1)
endif()
if(PSP_BROWSER_JS_CALL_COUNTS)
    target_compile_definitions(qjs PRIVATE CONFIG_TILEFINCH_CALL_COUNTS=1)
endif()
if(PSP_BROWSER_JS_OP_COUNTS)
    target_compile_definitions(qjs PRIVATE CONFIG_TILEFINCH_OP_COUNTS=1)
endif()
if(PSP_BROWSER_QUICKJS_COMPACT_CHAR_ARRAY)
    target_compile_definitions(qjs PRIVATE
        CONFIG_TILEFINCH_COMPACT_CHAR_ARRAY=1)
endif()
if(NOT PSP_BROWSER_QUICKJS_FUNCTION_RECYCLE)
    target_compile_definitions(qjs PRIVATE
        CONFIG_DISABLE_FUNCTION_STORAGE_RECYCLE=1)
endif()
if(NOT PSP_BROWSER_QUICKJS_PORTABLE_REGION)
    target_compile_definitions(qjs PRIVATE
        CONFIG_DISABLE_PORTABLE_REGION=1)
endif()
# Profile-guided optimisation of the engine objects on the PSP
# (.private-investigations/PERFORMANCE_LEDGER.md, "Profile-guided engine
# build"). Both are off by default and neither touches any other object.
#
# GENERATE instruments the engine with arc and value counters (libgcov).
# A PSP program never runs exit(), so the browser writes the counters
# itself just before its clean-exit record, to pgo/ beside the EBOOT (a
# relative path, resolved against the EBOOT's directory). Train under
# PPSSPP only: scripts/train-quickjs-pgo.sh. The instrumented image is
# far over the .text ratchet (PSP_BROWSER_PSP_TEXT_LIMIT_OVERRIDE).
#
# USE names a directory of the resulting .gcda files. GCC finds a
# profile by its object's path, mangled ('/' -> '#') relative to the
# build tree (-fprofile-prefix-path), so a profile trained in one build
# directory applies in another, but only to the exact engine build it
# was trained on (the fingerprint below) and only when configured from
# the source path it was trained from
# (cmake/CheckQuickjsPgoSourceDir.cmake). Functions the training never
# ran are compiled at -O2 as if there were no profile
# (-fprofile-partial-training) rather than optimized for size, since
# other sites run engine paths chatgpt.com does not. The passes
# -fprofile-use turns on for the whole file still reach them, except
# loop unrolling, which is off (below).
option(PSP_BROWSER_QUICKJS_PGO_GENERATE
    "Instrument the PSP QuickJS objects for profile collection (training builds)" OFF)
set(PSP_BROWSER_QUICKJS_PGO_USE "" CACHE PATH
    "Directory of QuickJS .gcda profiles to optimize the PSP engine with")
if(PSP_BROWSER_QUICKJS_PGO_GENERATE OR PSP_BROWSER_QUICKJS_PGO_USE)
    if(NOT PSP)
        message(FATAL_ERROR
            "PSP_BROWSER_QUICKJS_PGO_* apply to the PSP cross-build only")
    endif()
    if(PSP_BROWSER_QUICKJS_PGO_GENERATE AND PSP_BROWSER_QUICKJS_PGO_USE)
        message(FATAL_ERROR "PSP_BROWSER_QUICKJS_PGO_GENERATE and "
            "PSP_BROWSER_QUICKJS_PGO_USE are mutually exclusive")
    endif()
    # What a profile is valid for: the compiler, every engine source and
    # header, and the engine's flags and definitions as configured so
    # far (build-tree paths in the prefix maps excepted). Experiment
    # flags (PSP_BROWSER_QUICKJS_OPT_FLAGS) are not in it; a change that
    # alters control flow still fails the compile (-Wcoverage-mismatch
    # stays an error).
    set(tilefinch_quickjs_pgo_inputs
        "compiler=${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}")
    file(GLOB tilefinch_quickjs_pgo_files
        "${quickjs_SOURCE_DIR}/*.c" "${quickjs_SOURCE_DIR}/*.h")
    list(SORT tilefinch_quickjs_pgo_files)
    foreach(tilefinch_quickjs_pgo_file IN LISTS tilefinch_quickjs_pgo_files)
        file(SHA256 "${tilefinch_quickjs_pgo_file}" tilefinch_quickjs_pgo_hash)
        get_filename_component(tilefinch_quickjs_pgo_name
            "${tilefinch_quickjs_pgo_file}" NAME)
        string(APPEND tilefinch_quickjs_pgo_inputs
            "\n${tilefinch_quickjs_pgo_name}=${tilefinch_quickjs_pgo_hash}")
    endforeach()
    string(TOUPPER "${CMAKE_BUILD_TYPE}" tilefinch_quickjs_pgo_config)
    get_directory_property(tilefinch_quickjs_pgo_dir_options COMPILE_OPTIONS)
    get_directory_property(tilefinch_quickjs_pgo_dir_defs COMPILE_DEFINITIONS)
    # The PSP toolchain's directory properties can be appended twice
    # (seen between otherwise identical trees); a repeated include
    # directory or definition does not change the compile.
    list(REMOVE_DUPLICATES tilefinch_quickjs_pgo_dir_options)
    list(REMOVE_DUPLICATES tilefinch_quickjs_pgo_dir_defs)
    foreach(tilefinch_quickjs_pgo_property
            COMPILE_OPTIONS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES
            C_STANDARD C_EXTENSIONS SOURCES)
        get_target_property(tilefinch_quickjs_pgo_value qjs
            ${tilefinch_quickjs_pgo_property})
        if(tilefinch_quickjs_pgo_property STREQUAL "INCLUDE_DIRECTORIES"
                OR tilefinch_quickjs_pgo_property STREQUAL "COMPILE_DEFINITIONS")
            list(REMOVE_DUPLICATES tilefinch_quickjs_pgo_value)
        endif()
        string(APPEND tilefinch_quickjs_pgo_inputs
            "\n${tilefinch_quickjs_pgo_property}=${tilefinch_quickjs_pgo_value}")
    endforeach()
    # Per-source options (libunicode.c's -Os) shape the objects too.
    foreach(tilefinch_quickjs_pgo_source
            quickjs.c dtoa.c libregexp.c libunicode.c cutils.c)
        get_source_file_property(tilefinch_quickjs_pgo_value
            "${quickjs_SOURCE_DIR}/${tilefinch_quickjs_pgo_source}"
            COMPILE_OPTIONS)
        if(tilefinch_quickjs_pgo_value)
            string(APPEND tilefinch_quickjs_pgo_inputs
                "\n${tilefinch_quickjs_pgo_source}-options=${tilefinch_quickjs_pgo_value}")
        endif()
    endforeach()
    string(APPEND tilefinch_quickjs_pgo_inputs
        "\nflags=${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_${tilefinch_quickjs_pgo_config}}"
        "\ndirectory-options=${tilefinch_quickjs_pgo_dir_options}"
        "\ndirectory-definitions=${tilefinch_quickjs_pgo_dir_defs}")
    # The prefix maps and absolute paths (SOURCES, INCLUDE_DIRECTORIES)
    # name the checkout and build tree, not the engine.
    string(REGEX REPLACE "-f(file|debug|macro)-prefix-map=[^;\n]*;?" ""
        tilefinch_quickjs_pgo_inputs "${tilefinch_quickjs_pgo_inputs}")
    # The build tree may sit inside the checkout: map it first.
    string(REPLACE "${CMAKE_BINARY_DIR}" "<build>"
        tilefinch_quickjs_pgo_inputs "${tilefinch_quickjs_pgo_inputs}")
    string(REPLACE "${CMAKE_CURRENT_SOURCE_DIR}" "<source>"
        tilefinch_quickjs_pgo_inputs "${tilefinch_quickjs_pgo_inputs}")
    if(DEFINED ENV{PSPDEV} AND NOT "$ENV{PSPDEV}" STREQUAL "")
        string(REPLACE "$ENV{PSPDEV}" "<pspdev>"
            tilefinch_quickjs_pgo_inputs "${tilefinch_quickjs_pgo_inputs}")
    endif()
    string(SHA256 tilefinch_quickjs_pgo_fingerprint
        "${tilefinch_quickjs_pgo_inputs}")
    string(SUBSTRING "${tilefinch_quickjs_pgo_fingerprint}" 0 24
        tilefinch_quickjs_pgo_fingerprint)
    set(TILEFINCH_QUICKJS_PGO_FINGERPRINT "${tilefinch_quickjs_pgo_fingerprint}"
        CACHE INTERNAL "Engine build a QuickJS PGO profile is valid for" FORCE)
    file(WRITE "${CMAKE_BINARY_DIR}/quickjs-pgo-fingerprint.txt"
        "${tilefinch_quickjs_pgo_inputs}\n")
endif()
if(PSP_BROWSER_QUICKJS_PGO_GENERATE)
    message(WARNING "QuickJS is instrumented for profile collection: "
        "training build, not a shippable image")
    target_compile_options(qjs PRIVATE
        -fprofile-generate=pgo
        -fprofile-update=single
        "-fprofile-prefix-path=${CMAKE_BINARY_DIR}")
    target_link_libraries(qjs PUBLIC gcov)
elseif(PSP_BROWSER_QUICKJS_PGO_USE)
    file(GLOB tilefinch_quickjs_pgo_profiles
        "${PSP_BROWSER_QUICKJS_PGO_USE}/*.gcda")
    if(NOT tilefinch_quickjs_pgo_profiles)
        message(FATAL_ERROR "PSP_BROWSER_QUICKJS_PGO_USE="
            "${PSP_BROWSER_QUICKJS_PGO_USE} holds no .gcda profiles")
    endif()
    # scripts/train-quickjs-pgo.sh records the fingerprint it trained.
    # GCC looks a function's profile up by an id that includes its
    # source line, so one line added near the top of quickjs.c loses the
    # profile of nearly every function below it (measured: 1,230 of
    # them), and that build's quickjs.c object was 28% larger than with
    # no profile at all. A profile is valid for exactly one engine build.
    if(NOT EXISTS "${PSP_BROWSER_QUICKJS_PGO_USE}/PROVENANCE")
        message(FATAL_ERROR "${PSP_BROWSER_QUICKJS_PGO_USE} has no "
            "PROVENANCE: cannot tell which engine build the profile was "
            "trained on (scripts/train-quickjs-pgo.sh writes it)")
    endif()
    file(STRINGS "${PSP_BROWSER_QUICKJS_PGO_USE}/PROVENANCE"
        tilefinch_quickjs_pgo_trained REGEX "^fingerprint=")
    string(REPLACE "fingerprint=" "" tilefinch_quickjs_pgo_trained
        "${tilefinch_quickjs_pgo_trained}")
    if(NOT tilefinch_quickjs_pgo_trained STREQUAL
       TILEFINCH_QUICKJS_PGO_FINGERPRINT)
        message(FATAL_ERROR "The QuickJS profile in "
            "${PSP_BROWSER_QUICKJS_PGO_USE} was trained on engine build "
            "'${tilefinch_quickjs_pgo_trained}'; this one is "
            "${TILEFINCH_QUICKJS_PGO_FINGERPRINT} (inputs in "
            "${CMAKE_BINARY_DIR}/quickjs-pgo-fingerprint.txt). Retrain "
            "with scripts/train-quickjs-pgo.sh: a stale profile is worse "
            "than none.")
    endif()
    include(cmake/CheckQuickjsPgoSourceDir.cmake)
    tilefinch_check_quickjs_pgo_source_dir(
        "${PSP_BROWSER_QUICKJS_PGO_USE}" "${CMAKE_SOURCE_DIR}")
    # -fno-reorder-functions: no .text.hot/.text.unlikely function
    # grouping. The EBOOT's default link script would gather those
    # sections but the PSPLink PRX's linkfile.prx does not, so the two
    # would get different layouts. Whole-function ordering was measured
    # and rejected twice, by heat alone and as the tiered hot order
    # (.private-investigations/PERFORMANCE_LEDGER.md, "Profile-ordered
    # code layout" and "Tiered hot-function order";
    # docs/engineering/CODE_LAYOUT.md). Blocks inside each function are
    # still laid out by the profile.
    #
    # -fno-unroll-loops: -fprofile-use enables unrolling for every loop,
    # including functions the training never ran. That cost about 86 KB
    # of .text for 2-3% of the PPSSPP gain. Peeling, tracing and the
    # other profile-driven passes stay on. These options are not part of
    # the fingerprint, so changing them needs no retrain;
    # scripts/check-quickjs-pgo-size.sh checks the resulting size.
    target_compile_options(qjs PRIVATE
        "-fprofile-use=${PSP_BROWSER_QUICKJS_PGO_USE}"
        "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
        -fprofile-partial-training
        -fno-reorder-functions
        -fno-unroll-loops
        -Werror=coverage-mismatch
        -Werror=missing-profile)
    # A new profile must recompile the engine, not only a new source.
    get_target_property(tilefinch_quickjs_pgo_sources qjs SOURCES)
    set_property(SOURCE ${tilefinch_quickjs_pgo_sources}
        APPEND PROPERTY OBJECT_DEPENDS ${tilefinch_quickjs_pgo_profiles})
endif()
# Engine-only compiler flags for optimisation experiments, applied after
# the defaults and the PGO options above, so they can override either;
# empty for shipping presets. The sanitizer preset uses -O1 to avoid
# unoptimized interpreter spill frames exhausting its unchanged stack guard.
# On the PSP these flags do not override libunicode.c's -Os or the -Os
# pragma regions in quickjs.c and libregexp.c, except that -O0 or -Os turns
# the pragmas off (third_party/quickjs/README.md).
set(PSP_BROWSER_QUICKJS_OPT_FLAGS "" CACHE STRING
    "Extra compile options for the vendored QuickJS objects only")
if(PSP_BROWSER_QUICKJS_OPT_FLAGS)
    separate_arguments(tilefinch_quickjs_opt_flags
        NATIVE_COMMAND "${PSP_BROWSER_QUICKJS_OPT_FLAGS}")
    target_compile_options(qjs PRIVATE ${tilefinch_quickjs_opt_flags})
endif()

# WebAssembly is linked directly only in host labs. The PSP compiles the same
# pinned interpreter into a user PRX which is loaded on first WebAssembly use,
# keeping both its code and initialization off the boot path.
if((NOT PSP AND PSP_BROWSER_ENABLE_HOST_WEBASSEMBLY) OR PSP)
    if(PSP_BROWSER_WAMR_SOURCE_DIR)
        if(NOT EXISTS
           "${PSP_BROWSER_WAMR_SOURCE_DIR}/build-scripts/runtime_lib.cmake")
            message(FATAL_ERROR
                "PSP_BROWSER_WAMR_SOURCE_DIR is not a WAMR source tree: ${PSP_BROWSER_WAMR_SOURCE_DIR}")
        endif()
        set(TILEFINCH_WAMR_SOURCE_DIR
            "${PSP_BROWSER_WAMR_SOURCE_DIR}")
    else()
        FetchContent_Declare(
            tilefinch_wamr_source
            URL https://github.com/bytecodealliance/wasm-micro-runtime/archive/refs/tags/WAMR-2.4.5.tar.gz
            URL_HASH SHA256=1ab09d51099f276ca4a1d6629f6b589aab2bd0caa01445e05031a4bed22c199b
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            # MakeAvailable still handles pinned population and source-dir
            # overrides, but this deliberately nonexistent subdirectory keeps
            # WAMR's host-tool project out of PSP cross-builds.
            SOURCE_SUBDIR tilefinch-source-only)
        # WAMR's top-level project builds tools/AOT support and requires host
        # threading even during a PSP cross-build. Tilefinch consumes only
        # runtime_lib.cmake through the tightly configured subdirectory below,
        # so populate the pinned source without adding its project.
        FetchContent_MakeAvailable(tilefinch_wamr_source)
        set(TILEFINCH_WAMR_SOURCE_DIR
            "${tilefinch_wamr_source_SOURCE_DIR}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DPATCH_SOURCE_DIR=${TILEFINCH_WAMR_SOURCE_DIR}
            -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/wamr-2.4.5-unaligned-pointer-store.patch
            -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
            -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
        RESULT_VARIABLE wamr_patch_result)
    if(NOT wamr_patch_result EQUAL 0)
        message(FATAL_ERROR "Could not prepare the bounded WAMR source")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DPATCH_SOURCE_DIR=${TILEFINCH_WAMR_SOURCE_DIR}
            -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/wamr-2.4.5-browser-instantiation.patch
            -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
            -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
        RESULT_VARIABLE wamr_browser_patch_result)
    if(NOT wamr_browser_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Could not apply the WAMR browser-instantiation contract")
    endif()
    if(PSP)
        execute_process(
            COMMAND "${CMAKE_COMMAND}"
                -DPATCH_SOURCE_DIR=${TILEFINCH_WAMR_SOURCE_DIR}
                -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/wamr-2.4.5-psp-allegrex.patch
                -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
                -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
            RESULT_VARIABLE wamr_psp_patch_result)
        if(NOT wamr_psp_patch_result EQUAL 0)
            message(FATAL_ERROR "Could not prepare WAMR for Allegrex")
        endif()
    endif()
    if(PSP)
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr-psp"
            "${CMAKE_CURRENT_BINARY_DIR}/wamr-psp"
            EXCLUDE_FROM_ALL)
    else()
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr"
            "${CMAKE_CURRENT_BINARY_DIR}/wamr-runtime"
            EXCLUDE_FROM_ALL)
    endif()
endif()

if(PSP_BROWSER_VENDOR_DIR AND EXISTS "${PSP_BROWSER_VENDOR_DIR}/stb/stb_truetype.h")
    set(stb_SOURCE_DIR "${PSP_BROWSER_VENDOR_DIR}/stb")
else()
    FetchContent_Declare(
        stb
        URL https://github.com/nothings/stb/archive/31c1ad37456438565541f4919958214b6e762fb4.tar.gz
        URL_HASH SHA256=e4e3bba9c572a4a4148373a914d88ea0f0d11de8cc2c66739926e7eca0223319
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(stb)
endif()
# src/image_decode.c decodes a JPEG that is shown smaller than its source by
# storing each IDCT block box-averaged by 2, 4 or 8, so the full-resolution
# component planes never exist (stbi__jpeg.tilefinch_scale_shift; zero, the
# default for every other stb caller, is the unchanged upstream path). A
# progressive stream at a reduced scale keeps only each block's
# low-frequency coefficients and a map of its nonzero ones, and every
# progressive coefficient starts at zero.
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        -DPATCH_SOURCE_DIR=${stb_SOURCE_DIR}
        "-DPATCH_FILE=${PSP_BROWSER_STB_JPEG_SCALE_PATCH};${CMAKE_CURRENT_SOURCE_DIR}/patches/stb-31c1ad37-viewer-cancel.patch"
        -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
        -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
    RESULT_VARIABLE stb_patch_result)
if(NOT stb_patch_result EQUAL 0)
    message(FATAL_ERROR "Could not prepare the stb_image source")
endif()
# Trusted platform glyphs still use Budget and must recover from refusal.
# Keep geometry assertions; fix only allocation NULL handling in raster stages.
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        -DPATCH_SOURCE_DIR=${stb_SOURCE_DIR}
        -DPATCH_FILE=${PSP_BROWSER_STB_TRUETYPE_REFUSAL_PATCH}
        -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
        -P ${PSP_BROWSER_APPLY_PATCH_SCRIPT}
    RESULT_VARIABLE stb_truetype_patch_result)
if(NOT stb_truetype_patch_result EQUAL 0)
    message(FATAL_ERROR "Could not prepare the stb_truetype source")
endif()

if(PSP_BROWSER_VENDOR_DIR AND EXISTS "${PSP_BROWSER_VENDOR_DIR}/dejavu-fonts/ttf/DejaVuSans.ttf")
    set(dejavu_fonts_SOURCE_DIR "${PSP_BROWSER_VENDOR_DIR}/dejavu-fonts")
else()
    FetchContent_Declare(
        dejavu_fonts
        URL https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.zip
        URL_HASH SHA256=7576310b219e04159d35ff61dd4a4ec4cdba4f35c00e002a136f00e96a908b0a
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(dejavu_fonts)
endif()

set(PSP_BROWSER_SANS_FONT "${dejavu_fonts_SOURCE_DIR}/ttf/DejaVuSans.ttf"
    CACHE FILEPATH "TrueType sans-serif face used by the desktop lab")
set(PSP_BROWSER_SERIF_FONT "${dejavu_fonts_SOURCE_DIR}/ttf/DejaVuSerif.ttf"
    CACHE FILEPATH "TrueType serif face used by the desktop lab")
set(PSP_BROWSER_SANS_ITALIC_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSans-Oblique-Latin.ttf"
    CACHE FILEPATH "Bounded TrueType italic sans-serif face used by the desktop lab")
set(PSP_BROWSER_SANS_BOLD_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSans-Bold-Latin.ttf"
    CACHE FILEPATH "Bounded TrueType bold sans-serif face used by the desktop lab")
set(PSP_BROWSER_SERIF_BOLD_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSerif-Bold-Latin.ttf"
    CACHE FILEPATH "Bounded TrueType bold serif face used by the desktop lab")
set(PSP_BROWSER_PSP_SANS_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSans-Latin.ttf")
set(PSP_BROWSER_PSP_SERIF_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSerif-Latin.ttf")
set(PSP_BROWSER_METRIC_SANS_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/TilefinchSans-Regular.ttf"
    CACHE FILEPATH "Bounded Arial/Helvetica-metric TrueType fallback face")
set(PSP_BROWSER_METRIC_SANS_BOLD_FONT
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/TilefinchSans-Bold.ttf"
    CACHE FILEPATH "Bounded bold Arial/Helvetica-metric TrueType fallback face")

if(PSP_BROWSER_VENDOR_DIR AND EXISTS "${PSP_BROWSER_VENDOR_DIR}/nanosvg/src/nanosvg.h")
    set(nanosvg_SOURCE_DIR "${PSP_BROWSER_VENDOR_DIR}/nanosvg")
else()
    FetchContent_Declare(
        nanosvg
        URL https://github.com/memononen/nanosvg/archive/239e102ec2c691f2902e20ace2ed36ee4a35cfe6.tar.gz
        URL_HASH SHA256=2bc68bdb518d7800252042e5cad50a0ab321596f0cbf49ef2a752926329063d2
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(nanosvg)
endif()
set(nanosvg_patches
    "${PSP_BROWSER_NANOSVG_PATCH}" "${PSP_BROWSER_NANOSVG_GEOMETRY_PATCH}"
    "${PSP_BROWSER_NANOSVG_DIVISIONS_PATCH}" "${PSP_BROWSER_NANOSVG_ALLOCATION_PATCH}"
    "${PSP_BROWSER_NANOSVG_COVERAGE_PATCH}"
    "${PSP_BROWSER_NANOSVG_NUMBER_PATCH}" "${PSP_BROWSER_NANOSVG_ROWS_PATCH}"
    "${PSP_BROWSER_NANOSVG_STYLE_PATCH}" "${PSP_BROWSER_NANOSVG_COLOR_PATCH}"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/nanosvg-239e102-current-color.patch")
# The NanoSVG patches form a chain (the row-bounds patch rewrites the
# bounded-fixed-edges limit), so they go to cmake/apply_patch.cmake as one
# ordered list: an earlier patch the tree has no record of is checked with
# the later ones that rewrote it taken off.
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=${nanosvg_SOURCE_DIR}"
        "-DPATCH_FILE=${nanosvg_patches}"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${PSP_BROWSER_APPLY_PATCH_SCRIPT}"
    RESULT_VARIABLE nanosvg_patch_result)
if(NOT nanosvg_patch_result EQUAL 0)
    message(FATAL_ERROR "Could not prepare the NanoSVG source")
endif()
# Upstream configures a standalone C copy before we patch the headers.
# Refresh it on the same configure, including when upgrading a patched tree.
if(TARGET nanosvg)
    configure_file("${nanosvg_SOURCE_DIR}/src/nanosvg.h" "${nanosvg_BINARY_DIR}/nanosvg.c")
endif()

# Decode-only WebP support.  Sites increasingly sign the requested WebP
# transform into their CDN URLs, so content negotiation or URL rewriting
# cannot recover a JPEG/PNG sibling.  Keep encoders, tools, animation helpers,
# threading, and SIMD out of the PSP-sized browser binary.
set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(WEBP_USE_THREAD OFF CACHE BOOL "" FORCE)
set(WEBP_ENABLE_SIMD OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    libwebp
    URL https://github.com/webmproject/libwebp/archive/refs/tags/v1.6.0.tar.gz
    URL_HASH SHA256=93a852c2b3efafee3723efd4636de855b46f9fe1efddd607e1f42f60fc8f2136
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(libwebp)
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=${libwebp_SOURCE_DIR}"
        "-DPATCH_FILE=${PSP_BROWSER_WEBP_ALPHA_PATCH}"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${PSP_BROWSER_APPLY_PATCH_SCRIPT}"
    RESULT_VARIABLE webp_patch_result)
if(NOT webp_patch_result EQUAL 0)
    message(FATAL_ERROR "Could not apply bounded WebP alpha-history patch")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        "-DPATCH_SOURCE_DIR=${libwebp_SOURCE_DIR}"
        "-DPATCH_FILE=${PSP_BROWSER_WEBP_ALPHA_FRAME_PATCH}"
        "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
        -P "${PSP_BROWSER_APPLY_PATCH_SCRIPT}"
    RESULT_VARIABLE webp_frame_patch_result)
if(NOT webp_frame_patch_result EQUAL 0)
    message(FATAL_ERROR "Could not remove unused WebP frame alpha reservation")
endif()
# Upstream always declares its encoder libraries even when every encoder tool
# is disabled. Tilefinch links only webpdecoder; keep the unrelated encoder,
# demux, and sharp-YUV targets out of the ordinary `all` build so adding WebP
# does not turn each clean host build into an encoder build.
# src/image_decode.c decodes to MODE_RGBA only. WEBP_REDUCE_CSP keeps the
# RGBA/BGRA (and premultiplied) fancy upsamplers and drops the RGB, BGR,
# ARGB, RGBA-4444 and RGB-565 copies (about 4 KB of PSP .text); the RGBA
# path compiles identically, so decoded pixels do not change.
target_compile_definitions(webpdspdecode PRIVATE WEBP_REDUCE_CSP)
# Every libwebp allocation goes through WebPSafeMalloc/WebPSafeCalloc/
# WebPSafeFree in utils.c. Route them to src/image_decode.c, which charges
# the decode's Budget, so a WebP decode is accounted exactly (and refused when
# it does not fit) instead of pre-reserving a per-source-pixel estimate.
set_source_files_properties("${libwebp_SOURCE_DIR}/src/utils/utils.c"
    TARGET_DIRECTORY webputilsdecode
    PROPERTIES COMPILE_DEFINITIONS
        "malloc=tilefinch_webp_malloc;calloc=tilefinch_webp_calloc;free=tilefinch_webp_free")
foreach(_tilefinch_unused_webp_target
        sharpyuv webpencode webpdsp webputils webp webpdemux)
    if(TARGET ${_tilefinch_unused_webp_target})
        set_target_properties(${_tilefinch_unused_webp_target}
            PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()
if(PSP)
    # libwebp enables -fPIC for ordinary Unix builds. Allegrex's EABI rejects
    # PIC, so let the trailing option override the upstream default exactly as
    # the existing Lexbor and FreeType PSP accommodations do.
    target_compile_options(webpdecode PRIVATE -fno-pic)
    target_compile_options(webpdspdecode PRIVATE -fno-pic)
    target_compile_options(webputilsdecode PRIVATE -fno-pic)
endif()
