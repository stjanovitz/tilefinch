add_executable(tilefinch-core-embedder main.c)
target_link_libraries(tilefinch-core-embedder PRIVATE tilefinch_core)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(tilefinch-core-embedder PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(PSP_BROWSER_BUILD_TESTS)
    add_test(NAME tilefinch-core-embedder-tests COMMAND tilefinch-core-embedder
        "${CMAKE_CURRENT_SOURCE_DIR}/demo.html")
    set_tests_properties(tilefinch-core-embedder-tests PROPERTIES
        LABELS "tilefinch;unit;engine;embedder" TIMEOUT 20)
    if(PSP_BROWSER_ENABLE_FETCH_TRACE)
        add_test(NAME tilefinch-core-embedder-cancel-tests
            COMMAND tilefinch-core-embedder
                "${CMAKE_CURRENT_SOURCE_DIR}/demo.html" --replay
                "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async")
        set_tests_properties(tilefinch-core-embedder-cancel-tests PROPERTIES
            LABELS "tilefinch;unit;engine;embedder" TIMEOUT 20)
    endif()
    add_dependencies(tilefinch-test-binaries tilefinch-core-embedder)
endif()
