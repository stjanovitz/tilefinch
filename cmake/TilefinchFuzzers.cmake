# Airlock LibFuzzer targets and deterministic CTest smoke runner.
#
# Ordinary host test builds always compile and run tilefinch-airlock-fuzz-smoke-tests
# (all 9 airlocks on curated crash seeds + deterministic mutations, asserting zero
# Budget leaks). Pass -DTILEFINCH_BUILD_FUZZERS=ON with a LibFuzzer-capable Clang
# (e.g. Homebrew LLVM on macOS or Clang on Linux) to build all 9 standalone
# -fsanitize=fuzzer,address,undefined binaries.

option(TILEFINCH_BUILD_FUZZERS
    "Build standalone LibFuzzer + ASan/UBSan airlock targets" OFF)

if(PSP_BROWSER_BUILD_TESTS AND NOT PSP_BROWSER_PSP)
    add_executable(tilefinch-airlock-fuzz-smoke-tests
        fuzz/fuzz_standalone_main.c
        fuzz/fuzz_css_parser.c
        fuzz/fuzz_clip_shape.c
        fuzz/fuzz_image_decode.c
        fuzz/fuzz_csp_security_gate.c
        fuzz/fuzz_media_demux.c
        fuzz/fuzz_html_layout_render.c
        fuzz/fuzz_js_dom_runtime.c
        fuzz/fuzz_http_cookies_paths.c
        fuzz/fuzz_wasm_module.c
        fuzz/fuzz_stateful_dom_gc.c
        fuzz/fuzz_storage_zip_update.c
        fuzz/fuzz_webgl_reader_svg.c)
    target_compile_definitions(tilefinch-airlock-fuzz-smoke-tests
        PRIVATE TILEFINCH_FUZZ_COMBINED_SMOKE=1)
    target_include_directories(tilefinch-airlock-fuzz-smoke-tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
                ${CMAKE_CURRENT_SOURCE_DIR}/fuzz)
    target_link_libraries(tilefinch-airlock-fuzz-smoke-tests
        PRIVATE tilefinch_core tilefinch_diagnostic_qr)
    add_test(NAME tilefinch-airlock-fuzz-smoke-tests
        COMMAND tilefinch-airlock-fuzz-smoke-tests)
    set_tests_properties(tilefinch-airlock-fuzz-smoke-tests PROPERTIES
        LABELS "tilefinch;unit;security;fuzz;memory"
        TIMEOUT 120)
endif()

if(TILEFINCH_BUILD_FUZZERS AND NOT PSP_BROWSER_PSP)
    # Instrument tilefinch_core with sanitizer coverage so LibFuzzer gets
    # edge-guided feedback across every parser, decoder, layout, render,
    # cookie, QuickJS, and WAMR bridge path.
    target_compile_options(tilefinch_core PRIVATE -fsanitize=fuzzer-no-link)
    target_link_options(tilefinch_core PRIVATE -fsanitize=fuzzer-no-link)
    set(TILEFINCH_FUZZ_SAN_FLAGS
        -fsanitize=fuzzer,address,undefined
        -fsanitize=signed-integer-overflow,integer-divide-by-zero
        -fno-sanitize=function
        -fno-sanitize-recover=all)
    foreach(fuzz_entry
            "fuzz-css-parser:fuzz/fuzz_css_parser.c"
            "fuzz-clip-shape:fuzz/fuzz_clip_shape.c"
            "fuzz-image-decode:fuzz/fuzz_image_decode.c"
            "fuzz-csp-security-gate:fuzz/fuzz_csp_security_gate.c"
            "fuzz-media-demux:fuzz/fuzz_media_demux.c"
            "fuzz-html-layout-render:fuzz/fuzz_html_layout_render.c"
            "fuzz-js-dom-runtime:fuzz/fuzz_js_dom_runtime.c"
            "fuzz-http-cookies-paths:fuzz/fuzz_http_cookies_paths.c"
            "fuzz-wasm-module:fuzz/fuzz_wasm_module.c"
            "fuzz-stateful-dom-gc:fuzz/fuzz_stateful_dom_gc.c"
            "fuzz-storage-zip-update:fuzz/fuzz_storage_zip_update.c"
            "fuzz-webgl-reader-svg:fuzz/fuzz_webgl_reader_svg.c")
        string(REPLACE ":" ";" fuzz_parts "${fuzz_entry}")
        list(GET fuzz_parts 0 fuzz_target)
        list(GET fuzz_parts 1 fuzz_source)
        add_executable(${fuzz_target} ${fuzz_source})
        target_include_directories(${fuzz_target}
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
                    ${CMAKE_CURRENT_SOURCE_DIR}/fuzz)
        target_link_libraries(${fuzz_target}
            PRIVATE tilefinch_core tilefinch_diagnostic_qr)
        target_compile_options(${fuzz_target} PRIVATE ${TILEFINCH_FUZZ_SAN_FLAGS})
        target_link_options(${fuzz_target} PRIVATE ${TILEFINCH_FUZZ_SAN_FLAGS})
    endforeach()
endif()
