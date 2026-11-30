cmake_minimum_required(VERSION 3.21)

if(NOT EXISTS "${BUILD_DIR}/CMakeCache.txt")
    message(FATAL_ERROR "not a PSP build directory: ${BUILD_DIR}")
endif()

# Match the target's if(variable) exactly, regardless of the cache entry type
# or spelling. In particular, string values like 0.0 are not false here.
load_cache("${BUILD_DIR}" READ_WITH_PREFIX cache_ TILEFINCH_PSP_VALIDATION_LOG)
if(cache_TILEFINCH_PSP_VALIDATION_LOG)
    message(FATAL_ERROR "This is a validation build; this smoke needs the "
        "shipping EBOOT.\nBuild directory: ${BUILD_DIR}\n"
        "TILEFINCH_PSP_VALIDATION_LOG=${cache_TILEFINCH_PSP_VALIDATION_LOG}")
endif()
