include(FetchContent)

# Use FetchContent's normal downloader and URL_HASH verification, even on
# hits. Share only its download directory, never sources, patches or stamps.
set(TILEFINCH_ARCHIVE_CACHE "$ENV{TILEFINCH_ARCHIVE_CACHE}" CACHE STRING
    "Absolute path to a private cache of pinned source archives")
macro(tilefinch_fetch_archive name)
    if(TILEFINCH_ARCHIVE_CACHE)
        if(NOT IS_ABSOLUTE "${TILEFINCH_ARCHIVE_CACHE}")
            message(FATAL_ERROR "TILEFINCH_ARCHIVE_CACHE must be absolute")
        endif()
        cmake_parse_arguments(_tf_pin "" "URL_HASH" "" ${ARGN})
        string(LENGTH "${_tf_pin_URL_HASH}" _tf_pin_length)
        if(NOT _tf_pin_length EQUAL 71 OR NOT _tf_pin_URL_HASH MATCHES "^SHA256=([a-f0-9]+)$")
            message(FATAL_ERROR "Missing SHA256 pin for ${name}")
        endif()
        # The downloader can replace a partial or corrupt archive. Hold the
        # lock through extraction so a second configure cannot race the read.
        set(_tf_download "${TILEFINCH_ARCHIVE_CACHE}/${CMAKE_MATCH_1}")
        file(LOCK "${_tf_download}" DIRECTORY TIMEOUT 300)
        FetchContent_Declare(${name} ${ARGN} DOWNLOAD_DIR "${_tf_download}")
        FetchContent_MakeAvailable(${name})
        file(LOCK "${_tf_download}" DIRECTORY RELEASE)
    else()
        FetchContent_Declare(${name} ${ARGN})
        FetchContent_MakeAvailable(${name})
    endif()
endmacro()
