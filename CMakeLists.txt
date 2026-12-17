cmake_minimum_required(VERSION 3.21)

project(psp_browser_tilefinch VERSION 0.1.64 LANGUAGES C)

# Build directories inside the source tree must be named in CMakePresets.json
# or in the short allowlist below. Sixty-one ad hoc trees (12 GB) accumulated
# in two months, and one of them ran stale binaries under ctest while
# reporting green. The check runs only on a fresh configure (no generated
# build files yet), so existing trees keep working; pass
# -DTILEFINCH_ALLOW_BUILD_DIR=ON for a deliberate experiment.
option(TILEFINCH_ALLOW_BUILD_DIR
    "Admit a build directory that CMakePresets.json does not name" OFF)
if(NOT TILEFINCH_ALLOW_BUILD_DIR
   AND NOT EXISTS "${CMAKE_BINARY_DIR}/Makefile"
   AND NOT EXISTS "${CMAKE_BINARY_DIR}/build.ninja")
    file(RELATIVE_PATH tilefinch_build_relative
         "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}")
    if(NOT tilefinch_build_relative MATCHES "^\.\./"
       AND NOT IS_ABSOLUTE "${tilefinch_build_relative}")
        file(READ "${CMAKE_SOURCE_DIR}/CMakePresets.json" tilefinch_presets)
        string(REGEX MATCHALL "\"binaryDir\": \"[^\"]*\""
               tilefinch_preset_dirs "${tilefinch_presets}")
        set(tilefinch_allowed_build_dirs
            # Device validation and update/e2e trees the scripts default to.
            build-preset-psp-validation
            build-psp-update-proof
            build-preset-psp-update-e2e
            # scripts/dev.sh and the lab scripts' default trees.
            build-dev
            build-release
            build-dev-sanitize
            build-bellard-current
            build-bellard-clean-impersonate
            # Hosts the fetched WAMR source the other trees reference.
            build-challenge-compression)
        foreach(entry IN LISTS tilefinch_preset_dirs)
            string(REGEX REPLACE ".*/([^/\"]+)\"$" "\\1" entry "${entry}")
            list(APPEND tilefinch_allowed_build_dirs "${entry}")
        endforeach()
        get_filename_component(tilefinch_build_name "${CMAKE_BINARY_DIR}" NAME)
        if(NOT tilefinch_build_name IN_LIST tilefinch_allowed_build_dirs)
            message(FATAL_ERROR
                "Build directory '${tilefinch_build_name}' is not a preset "
                "binaryDir (see CMakePresets.json). Configure through a preset, "
                "or pass -DTILEFINCH_ALLOW_BUILD_DIR=ON for a deliberate "
                "experiment and delete the tree when it is done.")
        endif()
    endif()
endif()

set(TILEFINCH_RELEASE_SEQUENCE "64" CACHE STRING
    "Monotonic signed release sequence compiled into this build")
set(TILEFINCH_UPDATE_ROOT_V1 "" CACHE FILEPATH
    "Public binary Tilefinch root-v1 metadata embedded into updater builds")
set(TILEFINCH_UPDATE_REPOSITORY_OWNER "stjanovitz" CACHE STRING
    "Public GitHub owner from which signed Tilefinch releases are fetched")
set(TILEFINCH_UPDATE_REPOSITORY_NAME "tilefinch" CACHE STRING
    "Public GitHub repository from which signed Tilefinch releases are fetched")
set(TILEFINCH_VOICE_COMPONENT_REPOSITORY_OWNER
    "${TILEFINCH_UPDATE_REPOSITORY_OWNER}" CACHE STRING
    "Public GitHub owner from which signed voice components are fetched")
set(TILEFINCH_VOICE_COMPONENT_REPOSITORY_NAME "tilefinch-models" CACHE STRING
    "Public GitHub repository from which signed voice components are fetched")
set(TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER
    "${TILEFINCH_UPDATE_REPOSITORY_OWNER}" CACHE STRING
    "Public GitHub owner from which signed glyph packs are fetched")
set(TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME "tilefinch-models" CACHE STRING
    "Public GitHub repository from which signed glyph packs are fetched")
if(NOT TILEFINCH_RELEASE_SEQUENCE MATCHES "^[0-9]+$")
    message(FATAL_ERROR "TILEFINCH_RELEASE_SEQUENCE must be an unsigned integer")
endif()
foreach(update_repository_part IN ITEMS
        TILEFINCH_UPDATE_REPOSITORY_OWNER
        TILEFINCH_UPDATE_REPOSITORY_NAME
        TILEFINCH_VOICE_COMPONENT_REPOSITORY_OWNER
        TILEFINCH_VOICE_COMPONENT_REPOSITORY_NAME
        TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER
        TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME)
    string(LENGTH "${${update_repository_part}}" update_repository_part_length)
    if(update_repository_part_length GREATER 63
       OR NOT "${${update_repository_part}}" MATCHES
              "^[A-Za-z0-9][A-Za-z0-9_.-]*$")
        message(FATAL_ERROR
            "${update_repository_part} is not a safe GitHub path component")
    endif()
endforeach()
configure_file(
    include/tilefinch/build_version.h.in
    generated/tilefinch/build_version.h @ONLY)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(TILEFINCH_UPDATE_ROOT_HEADER
    "${CMAKE_CURRENT_BINARY_DIR}/generated/tilefinch_update_root_data.h")
# Generated beside the header and copied only on change: rewriting it on
# every configure would recompile and relink the core each time.
set(_tilefinch_update_root_staging "${TILEFINCH_UPDATE_ROOT_HEADER}.new")
if(TILEFINCH_UPDATE_ROOT_V1)
    if(NOT EXISTS "${TILEFINCH_UPDATE_ROOT_V1}")
        message(FATAL_ERROR
            "TILEFINCH_UPDATE_ROOT_V1 does not exist: ${TILEFINCH_UPDATE_ROOT_V1}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${TILEFINCH_UPDATE_ROOT_V1}")
    execute_process(
        COMMAND ${CMAKE_COMMAND}
            "-DINPUT=${TILEFINCH_UPDATE_ROOT_V1}"
            "-DOUTPUT=${_tilefinch_update_root_staging}"
            -DNAME=tilefinch_update_root_v1
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bin2c.cmake"
        COMMAND_ERROR_IS_FATAL ANY)
    message(STATUS
        "Secure updater: embedded public root ${TILEFINCH_UPDATE_ROOT_V1}")
else()
    file(WRITE "${_tilefinch_update_root_staging}"
"/* No release trust root was configured for this build. */
#include <stddef.h>
static const unsigned char tilefinch_update_root_v1[1] = {0};
static const size_t tilefinch_update_root_v1_length = 0;
")
    message(STATUS
        "Secure updater: disabled until TILEFINCH_UPDATE_ROOT_V1 is configured")
endif()
file(COPY_FILE "${_tilefinch_update_root_staging}"
    "${TILEFINCH_UPDATE_ROOT_HEADER}" ONLY_IF_DIFFERENT)


# The build graph is split by ownership. These modules intentionally share
# directory scope so existing cache options and target variables remain stable.
option(TILEFINCH_LIBRARY_ONLY "Configure only the host library and installed C interface" OFF)
if(TILEFINCH_LIBRARY_ONLY)
    if(PSP)
        message(FATAL_ERROR "The standalone library requires a host toolchain")
    endif()
    set(PSP_BROWSER_BUILD_TESTS OFF)
    option(TILEFINCH_LIBRARY_WASM "Include WASM in libtilefinch" ON)
    if(NOT TILEFINCH_LIBRARY_WASM)
        set(PSP_BROWSER_ENABLE_HOST_WEBASSEMBLY OFF)
    endif()
endif()
include(cmake/TilefinchDependencies.cmake)
include(cmake/TilefinchCore.cmake)
if(TILEFINCH_LIBRARY_ONLY)
    set(TILEFINCH_BUILD_EMBED_API ON)
    include(cmake/TilefinchLibrary.cmake)
    add_subdirectory(embed)
    return()
endif()
include(cmake/TilefinchUiResources.cmake)
option(TILEFINCH_BUILD_LIBRARY "Build the standalone libtilefinch SDK" OFF)
option(TILEFINCH_BUILD_SDL_FRONTEND "Build the experimental SDL3 desktop frontend" OFF)
option(TILEFINCH_BUILD_EMBED_API "Install the experimental host embedding API" OFF)
if(TILEFINCH_BUILD_LIBRARY)
    set(TILEFINCH_BUILD_EMBED_API ON)
endif()
if(NOT PSP AND (TILEFINCH_BUILD_EMBED_API OR TILEFINCH_BUILD_SDL_FRONTEND))
    include(cmake/TilefinchLibrary.cmake)
endif()
# The device uses the same view owner and operations as the installed SDK,
# with the platform-configured engine and no host service registry.
if(PSP OR PSP_BROWSER_BUILD_TESTS)
    add_library(tilefinch_device_view STATIC embed/view.c)
    if(NOT PSP)
        target_sources(tilefinch_device_view PRIVATE src/youtube_device.c)
    endif()
    target_compile_definitions(tilefinch_device_view PRIVATE TILEFINCH_DEVICE_VIEW=1)
    target_link_libraries(tilefinch_device_view PUBLIC tilefinch_core)
    if(PSP)
        set_target_properties(tilefinch_device_view PROPERTIES OUTPUT_NAME tilefinch)
        add_library(Tilefinch::Tilefinch ALIAS tilefinch_device_view)
        add_custom_target(libtilefinch DEPENDS tilefinch_device_view)
    endif()
endif()
include(cmake/TilefinchTargets.cmake)
include(cmake/TilefinchPspCompactLink.cmake)
if(TARGET psp-browser-script AND NOT TILEFINCH_PSP_VALIDATION_LOG AND
   CMAKE_VERSION VERSION_GREATER_EQUAL 3.27 AND CMAKE_GENERATOR STREQUAL "Unix Makefiles")
    # Obtain the real target graph and link order, including toolchain flags.
    # GCC's depfiles supply the transitive headers of the sample frontend.
    cmake_file_api(QUERY API_VERSION 1 CODEMODEL 2)
    install(CODE "
        execute_process(COMMAND \"${Python3_EXECUTABLE}\"
            \"${CMAKE_CURRENT_SOURCE_DIR}/scripts/install-psp-sdk.py\"
            \"${CMAKE_CURRENT_BINARY_DIR}\" \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\"
            \"${TILEFINCH_PSP_TEXT_LIMIT}\" COMMAND_ERROR_IS_FATAL ANY)"
        COMPONENT tilefinch-device EXCLUDE_FROM_ALL)
endif()
include(cmake/PspSwdec.cmake)
include(cmake/TilefinchTests.cmake)

option(TILEFINCH_BUILD_CORE_EMBEDDER
    "Build the experimental headless core embedding example" OFF)
if(TARGET tilefinch_embed)
    add_subdirectory(embed)
endif()

if(TILEFINCH_BUILD_CORE_EMBEDDER AND NOT PSP)
    add_subdirectory(examples/core-embedder)
endif()

if(TILEFINCH_BUILD_SDL_FRONTEND AND NOT PSP)
    add_subdirectory(frontends)
endif()

option(TILEFINCH_BUILD_FUZZERS
    "Build the libFuzzer parser targets in tests/fuzz (clang only)" OFF)
if(TILEFINCH_BUILD_FUZZERS AND NOT PSP)
    add_subdirectory(tests/fuzz)
endif()
