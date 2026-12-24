# The device-cost gate boots PPSSPP, so it stays out of the default lane
# until someone asks for it. It is registered either way (see
# tilefinch-device-cost-tests below) so `ctest -N` always names it.
option(TILEFINCH_DEVICE_COST_GATE
    "Enable the PPSSPP device-cost baseline test in CTest" OFF)
set(TILEFINCH_DEVICE_COST_BUILD_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/build-preset-psp-validation" CACHE PATH
    "PSP build directory (TILEFINCH_PSP_VALIDATION_LOG=ON) the device-cost gate boots")

# The swdec bit-exactness gate builds the decoder bench and runs it under
# PPSSPP: opt-in like the device-cost gate, registered either way.
option(TILEFINCH_SWDEC_CRC_GATE
    "Enable the PPSSPP swdec CAVLC/CABAC bit-exactness test in CTest" OFF)
set(TILEFINCH_SWDEC_CRC_SOURCE_DIR "" CACHE PATH
    "Prepared swdec workspace (scripts/prepare-swdec-ffmpeg.sh) the swdec CRC gate builds against")

if(PSP_BROWSER_BUILD_TESTS)
    enable_testing()
    # Register the dependency at the same site that creates each test binary.
    # Conditional suites therefore cannot drift out of the dev.sh build gate.
    function(tilefinch_add_test_binary target)
        add_executable(${target} ${ARGN})
        set_property(GLOBAL APPEND PROPERTY TILEFINCH_TEST_BINARIES ${target})
    endfunction()
    # A test decided by its output and its exit status together:
    #   tilefinch_add_output_test(<name> COMMAND <program> <args>...
    #       EXPECT <pattern>... [REJECT <pattern>...] TIMEOUT <seconds>)
    # cmake/RunOutputTest.cmake runs the command; it passes only when the
    # command exits 0, every EXPECT pattern matches and no REJECT pattern
    # does. The sanitizer and CHECK failure lines are always rejected. Use
    # this, never CTest's own output patterns: those ignore the exit status.
    set(TILEFINCH_OUTPUT_TEST_REJECT
        "AddressSanitizer" "LeakSanitizer" "UndefinedBehaviorSanitizer"
        "runtime error: " "CHECK failed")
    function(tilefinch_add_output_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "" "TIMEOUT"
            "COMMAND;EXPECT;REJECT")
        if(NOT arg_COMMAND OR NOT arg_EXPECT OR NOT arg_TIMEOUT
           OR arg_UNPARSED_ARGUMENTS)
            message(FATAL_ERROR "tilefinch_add_output_test(${name}) needs "
                "COMMAND, EXPECT and TIMEOUT")
        endif()
        list(POP_FRONT arg_COMMAND program)
        if(TARGET "${program}")
            set(program "$<TARGET_FILE:${program}>")
        endif()
        # The runner stops the command first, so a hang reports the
        # runner's own failure inside CTest's unchanged timeout.
        set(command_timeout ${arg_TIMEOUT})
        if(arg_TIMEOUT GREATER 4)
            math(EXPR command_timeout "${arg_TIMEOUT} - 2")
        endif()
        set(spec "set(TILEFINCH_OUTPUT_TIMEOUT ${command_timeout})\n")
        string(APPEND spec "set(TILEFINCH_EXPECT")
        foreach(pattern IN LISTS arg_EXPECT)
            string(APPEND spec "\n    [==[${pattern}]==]")
        endforeach()
        string(APPEND spec ")\nset(TILEFINCH_REJECT")
        foreach(pattern IN LISTS arg_REJECT TILEFINCH_OUTPUT_TEST_REJECT)
            string(APPEND spec "\n    [==[${pattern}]==]")
        endforeach()
        string(APPEND spec ")\n")
        set(spec_file "${CMAKE_CURRENT_BINARY_DIR}/output-tests/${name}.cmake")
        set(written "")
        if(EXISTS "${spec_file}")
            file(READ "${spec_file}" written)
        endif()
        if(NOT written STREQUAL spec)
            file(WRITE "${spec_file}" "${spec}")
        endif()
        add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND} -DTILEFINCH_OUTPUT_SPEC=${spec_file}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunOutputTest.cmake
                -- ${program} ${arg_COMMAND})
        set_tests_properties(${name} PROPERTIES TIMEOUT ${arg_TIMEOUT})
    endfunction()
    find_package(Threads REQUIRED)
    foreach(client IN ITEMS embed device_view)
        if(TARGET tilefinch_${client})
            set(probe tilefinch-${client}-journey-parity)
            tilefinch_add_test_binary(${probe} tests/test_frontend_parity.c)
            target_link_libraries(${probe} PRIVATE tilefinch_${client})
            if(client STREQUAL "device_view")
                target_compile_definitions(${probe} PRIVATE PARITY_DEVICE=1)
            endif()
            add_test(NAME ${probe} COMMAND ${probe} DejaVuSans-Latin.ttf
                WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/fonts")
            set_tests_properties(${probe} PROPERTIES LABELS "tilefinch;embedder;journey" TIMEOUT 20)
        endif()
    endforeach()
    tilefinch_add_test_binary(tilefinch-device-view-tests tests/test_device_view.c)
    target_link_libraries(tilefinch-device-view-tests PRIVATE tilefinch_device_view)
    add_test(NAME tilefinch-device-view-tests COMMAND tilefinch-device-view-tests
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-preview-scroll-ahead")
    set_tests_properties(tilefinch-device-view-tests PROPERTIES
        LABELS "tilefinch;embedder;psp" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-shared-helper-tests tests/test_shared_helpers.c)
    target_link_libraries(tilefinch-shared-helper-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-shared-helper-tests COMMAND tilefinch-shared-helper-tests)
    set_tests_properties(tilefinch-shared-helper-tests PROPERTIES
        LABELS "tilefinch;unit;media;storage" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-lexbor-table-tests tests/test_lexbor_tables.c)
    target_link_libraries(tilefinch-lexbor-table-tests PRIVATE lexbor_static)
    target_include_directories(tilefinch-lexbor-table-tests PRIVATE "${TILEFINCH_LEXBOR_TABLE_DIR}")
    add_test(NAME tilefinch-lexbor-table-tests COMMAND tilefinch-lexbor-table-tests)
    set_tests_properties(tilefinch-lexbor-table-tests PROPERTIES
        LABELS "tilefinch;unit;parser" TIMEOUT 30)
    add_test(NAME tilefinch-lexbor-table-generator-tests COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lexbor_table_generator.py"
        "${PSP_BROWSER_LEXBOR_SOURCE_DIR}/source/lexbor")
    set_tests_properties(tilefinch-lexbor-table-generator-tests PROPERTIES
        LABELS "tilefinch;unit;parser;tooling" TIMEOUT 30)
    add_test(NAME tilefinch-apply-patch-tests
        COMMAND ${CMAKE_COMMAND}
            -DTILEFINCH_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -DTILEFINCH_SCRATCH=${CMAKE_CURRENT_BINARY_DIR}/apply-patch-tests
            -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_apply_patch.cmake)
    set_tests_properties(tilefinch-apply-patch-tests PROPERTIES
        LABELS "tilefinch;unit;tooling" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-youtube-playlist-tests tests/test_youtube_playlist.c)
    target_link_libraries(tilefinch-youtube-playlist-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-youtube-playlist-tests COMMAND tilefinch-youtube-playlist-tests)
    set_tests_properties(tilefinch-youtube-playlist-tests PROPERTIES
        LABELS "tilefinch;unit;provider;media;journey" TIMEOUT 30)
    if(NOT PSP)
        tilefinch_add_test_binary(tilefinch-youtube-feed-auth-tests tests/test_youtube_feed_auth.c)
        target_link_libraries(tilefinch-youtube-feed-auth-tests PRIVATE tilefinch_core)
        add_test(NAME tilefinch-youtube-feed-auth-tests COMMAND tilefinch-youtube-feed-auth-tests)
        set_tests_properties(tilefinch-youtube-feed-auth-tests PROPERTIES
            LABELS "tilefinch;unit;provider" TIMEOUT 20)
    endif()
    tilefinch_add_test_binary(tilefinch-linked-video-preview-tests tests/test_linked_video_preview.c)
    target_link_libraries(tilefinch-linked-video-preview-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-linked-video-preview-tests COMMAND tilefinch-linked-video-preview-tests)
    set_tests_properties(tilefinch-linked-video-preview-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;resources" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-compact-controls-tests tests/test_compact_controls.c)
    target_link_libraries(tilefinch-compact-controls-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-compact-controls-tests COMMAND tilefinch-compact-controls-tests)
    set_tests_properties(tilefinch-compact-controls-tests PROPERTIES
        LABELS "tilefinch;unit;layout;controls" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-layout-shared-model-tests tests/test_layout_shared_models.c)
    target_link_libraries(tilefinch-layout-shared-model-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-layout-shared-model-tests COMMAND tilefinch-layout-shared-model-tests)
    set_tests_properties(tilefinch-layout-shared-model-tests PROPERTIES
        LABELS "tilefinch;unit;layout;controls" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-media-queries-tests tests/test_media_queries.c)
    target_link_libraries(tilefinch-media-queries-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-media-queries-tests COMMAND tilefinch-media-queries-tests)
    set_tests_properties(tilefinch-media-queries-tests PROPERTIES
        LABELS "tilefinch;unit;script;style" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-dom-intrinsics-tests tests/test_dom_intrinsics.c)
    target_link_libraries(tilefinch-dom-intrinsics-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-dom-intrinsics-tests COMMAND tilefinch-dom-intrinsics-tests)
    set_tests_properties(tilefinch-dom-intrinsics-tests PROPERTIES
        LABELS "tilefinch;unit;script;dom" TIMEOUT 20)
    tilefinch_add_test_binary(tilefinch-dom-native-reentry-tests tests/test_dom_native_reentry.c)
    target_link_libraries(tilefinch-dom-native-reentry-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-dom-native-reentry-tests COMMAND tilefinch-dom-native-reentry-tests)
    set_tests_properties(tilefinch-dom-native-reentry-tests PROPERTIES
        LABELS "tilefinch;unit;script;dom" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-web-crypto-tests tests/test_web_crypto.c)
    target_link_libraries(tilefinch-web-crypto-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-web-crypto-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-web-crypto-tests COMMAND tilefinch-web-crypto-tests)
    set_tests_properties(tilefinch-web-crypto-tests PROPERTIES
        LABELS "tilefinch;unit;script;security" TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-interface-snapshot-tests tests/test_interface_snapshot.c)
    target_link_libraries(tilefinch-interface-snapshot-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-interface-snapshot-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-interface-snapshot-tests COMMAND tilefinch-interface-snapshot-tests)
    set_tests_properties(tilefinch-interface-snapshot-tests PROPERTIES
        LABELS "tilefinch;unit;script;dom" TIMEOUT 60)
    # The same pages with every host native behind the JS profiler's
    # trampoline, which must stay browser code.
    add_test(NAME tilefinch-interface-snapshot-profile-tests COMMAND tilefinch-interface-snapshot-tests)
    set_tests_properties(tilefinch-interface-snapshot-profile-tests PROPERTIES
        LABELS "tilefinch;unit;script;dom" TIMEOUT 120
        ENVIRONMENT "TILEFINCH_TRACE_JS_PROFILE=1")
    tilefinch_add_test_binary(tilefinch-ui-language-tests tests/test_ui_language.c)
    target_link_libraries(tilefinch-ui-language-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-ui-language-tests PRIVATE
        TILEFINCH_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
        TILEFINCH_UI_RESOURCE_ROOT="${TILEFINCH_UI_RESOURCE_ROOT}")
    if(NOT PSP)
        add_dependencies(tilefinch-ui-language-tests tilefinch-ui-resources)
    endif()
    add_test(NAME tilefinch-ui-language-tests COMMAND tilefinch-ui-language-tests)
    set_tests_properties(tilefinch-ui-language-tests PROPERTIES
        LABELS "tilefinch;unit;ui;storage" TIMEOUT 20)
    # The catalog format's structural checks below the SHA-256 pin.
    tilefinch_add_test_binary(tilefinch-ui-language-format-tests tests/test_ui_language_format.c)
    target_link_libraries(tilefinch-ui-language-format-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-ui-language-format-tests PRIVATE
        TILEFINCH_UI_RESOURCE_ROOT="${TILEFINCH_UI_RESOURCE_ROOT}")
    if(NOT PSP)
        add_dependencies(tilefinch-ui-language-format-tests tilefinch-ui-resources)
    endif()
    add_test(NAME tilefinch-ui-language-format-tests COMMAND tilefinch-ui-language-format-tests)
    set_tests_properties(tilefinch-ui-language-format-tests PROPERTIES
        LABELS "tilefinch;unit;ui" TIMEOUT 20)
    if(NOT PSP)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME tilefinch-psp-hot-symbol-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psp_hot_symbol_sizes.py")
        set_tests_properties(tilefinch-psp-hot-symbol-tests PROPERTIES
            LABELS "tilefinch;unit;tooling;psp" TIMEOUT 30)
        add_test(NAME tilefinch-psp-hot-order-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psp_hot_order.py")
        set_tests_properties(tilefinch-psp-hot-order-tests PROPERTIES
            LABELS "tilefinch;unit;tooling;psp" TIMEOUT 30)
        tilefinch_add_test_binary(tilefinch-ui-language-layout-tests
            tests/test_ui_language_layout.c)
        target_link_libraries(tilefinch-ui-language-layout-tests PRIVATE tilefinch_psp_app_support)
        target_compile_definitions(tilefinch-ui-language-layout-tests PRIVATE
            TILEFINCH_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            TILEFINCH_UI_RESOURCE_ROOT="${TILEFINCH_UI_RESOURCE_ROOT}")
        add_dependencies(tilefinch-ui-language-layout-tests tilefinch-ui-resources)
        add_test(NAME tilefinch-ui-language-layout-tests COMMAND tilefinch-ui-language-layout-tests)
        # The test paints every chrome screen in every language, which takes
        # over two minutes under the sanitizers.
        if(CMAKE_C_FLAGS MATCHES "-fsanitize")
            set(TILEFINCH_UI_LAYOUT_TEST_TIMEOUT 240)
        else()
            set(TILEFINCH_UI_LAYOUT_TEST_TIMEOUT 60)
        endif()
        set_tests_properties(tilefinch-ui-language-layout-tests PROPERTIES
            LABELS "tilefinch;unit;ui;visual" TIMEOUT ${TILEFINCH_UI_LAYOUT_TEST_TIMEOUT})
        add_test(NAME tilefinch-ui-translations-generated-check
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_ui_translations.py
                --check --resource-dir "${TILEFINCH_UI_RESOURCE_ROOT}")
        set_tests_properties(tilefinch-ui-translations-generated-check PROPERTIES
            LABELS "tilefinch;unit;ui;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-indic-sequence-tests
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_indic_sequences.py")
        set_tests_properties(tilefinch-indic-sequence-tests PROPERTIES LABELS "tilefinch" TIMEOUT 30)
        # Every shipped literal status toast has an active-catalog key, and
        # the catalog keeps no key the browser no longer looks up.
        add_test(NAME tilefinch-ui-toast-catalog-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ui_toast_catalog.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-ui-toast-catalog-tests PROPERTIES
            LABELS "tilefinch;unit;ui;tooling" TIMEOUT 60)
        # Chrome colors come from the selected theme: no built-in accent
        # token, Ember hex or unlisted literal color in the painters.
        add_test(NAME tilefinch-ui-theme-color-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ui_theme_colors.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-ui-theme-color-tests PROPERTIES
            LABELS "tilefinch;unit;ui;tooling" TIMEOUT 30)
        add_test(NAME tilefinch-ui-translation-resources-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ui_translation_resources.py)
        set_tests_properties(tilefinch-ui-translation-resources-tests PROPERTIES
            LABELS "tilefinch;unit;ui;tooling" TIMEOUT 10)
        if(TARGET tilefinch-offline-library-fixture)
            add_test(NAME tilefinch-offline-app-fixture-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_offline_app_fixture.py
                    $<TARGET_FILE:tilefinch-offline-library-fixture>)
            set_tests_properties(tilefinch-offline-app-fixture-tests PROPERTIES
                LABELS "tilefinch;unit;offline;tooling" TIMEOUT 30)
        endif()
        add_test(NAME tilefinch-private-test-infrastructure-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_private_test_infrastructure.py)
        set_tests_properties(tilefinch-private-test-infrastructure-tests PROPERTIES
            LABELS "tilefinch;unit;tooling" TIMEOUT 30)
        if(TARGET tilefinch-video-motion)
            # Recorded-gameplay analyzer on synthetic ffmpeg clips (reports
            # Skipped, exit 77, without ffmpeg; no emulator).
            add_test(NAME tilefinch-game-video-analyzer-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_analyze_game_video.py
                    $<TARGET_FILE:tilefinch-video-motion>
                    $<TARGET_FILE:tilefinch-video-blink>)
            set_tests_properties(tilefinch-game-video-analyzer-tests PROPERTIES
                LABELS "tilefinch;unit;visual;tooling" TIMEOUT 120
                SKIP_RETURN_CODE 77)
        endif()
        add_test(NAME tilefinch-js-profile-report-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_js_profile_report.py)
        set_tests_properties(tilefinch-js-profile-report-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-work-vector-report-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_work_vector_report.py)
        set_tests_properties(tilefinch-work-vector-report-tests PROPERTIES
            LABELS "tilefinch;unit;performance;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-load-timeline-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_load_timeline.py)
        set_tests_properties(tilefinch-load-timeline-tests PROPERTIES
            LABELS "tilefinch;unit;performance;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-perf-journey-metrics-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_perf_journey_metrics.py)
        set_tests_properties(tilefinch-perf-journey-metrics-tests PROPERTIES
            LABELS "tilefinch;unit;performance;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-storage-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_storage.py)
        set_tests_properties(tilefinch-storage-tests PROPERTIES
            LABELS "tilefinch;unit;tooling" TIMEOUT 30)
        add_test(NAME tilefinch-library-benchmark-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_libtilefinch_benchmark.py)
        set_tests_properties(tilefinch-library-benchmark-tests PROPERTIES
            LABELS "tilefinch;unit;performance;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-census-tools-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_census_tools.py)
        set_tests_properties(tilefinch-census-tools-tests PROPERTIES
            LABELS "tilefinch;unit;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-buffered-reply-harness-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_buffered_reply_harness.py)
        set_tests_properties(tilefinch-buffered-reply-harness-tests PROPERTIES
            LABELS "tilefinch;unit;performance;tooling" TIMEOUT 10)
        if(TARGET psp-browser-interactive-lab)
            if(TARGET PkgConfig::TILEFINCH_FFMPEG)
                add_test(NAME tilefinch-host-player-cleanup-tests
                    COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_host_player_cleanup.py
                        $<TARGET_FILE:psp-browser-interactive-lab>)
                set_tests_properties(tilefinch-host-player-cleanup-tests PROPERTIES
                    LABELS "tilefinch;unit;media;lifecycle" TIMEOUT 40)
                add_test(NAME tilefinch-host-media-routing-tests
                    COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_host_media_routing.py
                        $<TARGET_FILE:psp-browser-interactive-lab>)
                set_tests_properties(tilefinch-host-media-routing-tests PROPERTIES
                    LABELS "tilefinch;unit;media;network" TIMEOUT 120)
            endif()
            add_test(NAME tilefinch-record-page-media-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_record_page_media.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-record-page-media-tests PROPERTIES
                LABELS "tilefinch;unit;media;network;trace" TIMEOUT 240)
            add_test(NAME tilefinch-visual-box-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_visual_boxes.py
                    $<TARGET_FILE:psp-browser-interactive-lab>
                    ${CMAKE_CURRENT_BINARY_DIR}/visual-boxes)
            set_tests_properties(tilefinch-visual-box-tests PROPERTIES
                LABELS "tilefinch;unit;layout;visual" TIMEOUT 60)
            add_test(NAME tilefinch-page-script-behaviour-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_page_script_behaviour.py
                    $<TARGET_FILE:psp-browser-interactive-lab>
                    ${CMAKE_CURRENT_BINARY_DIR}/page-script-behaviour)
            set_tests_properties(tilefinch-page-script-behaviour-tests
                PROPERTIES LABELS "tilefinch;unit;javascript" TIMEOUT 120)
            add_test(NAME tilefinch-interactive-until-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_interactive_until.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-interactive-until-tests PROPERTIES
                LABELS "tilefinch;unit;performance;tooling" TIMEOUT 30)
            add_test(NAME tilefinch-form-state-regression-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_form_state_audit.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-form-state-regression-tests PROPERTIES
                LABELS "tilefinch;unit;javascript;forms" TIMEOUT 30)
            add_test(NAME tilefinch-web-platform-batches-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_platform_batches.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-web-platform-batches-tests PROPERTIES
                LABELS "tilefinch;unit;javascript;dom" TIMEOUT 60)
            add_test(NAME tilefinch-js-profile-accounting-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_js_profile_accounting.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-js-profile-accounting-tests PROPERTIES
                LABELS "tilefinch;unit;javascript;tooling" TIMEOUT 30)
            add_test(NAME tilefinch-work-vector-determinism-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_work_vector_determinism.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-work-vector-determinism-tests PROPERTIES
                LABELS "tilefinch;unit;performance;tooling" TIMEOUT 120)
            add_test(NAME tilefinch-site-census-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_site_census.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            add_test(NAME tilefinch-host-shipping-font-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_host_shipping_fonts.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-host-shipping-font-tests PROPERTIES
                LABELS "tilefinch;unit;memory;tooling" TIMEOUT 60)
            set_tests_properties(tilefinch-site-census-tests PROPERTIES
                LABELS "tilefinch;unit;tooling" TIMEOUT 120)
            add_test(NAME tilefinch-psplink-basic-view-tooling-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psplink_basic_view.py)
            set_tests_properties(tilefinch-psplink-basic-view-tooling-tests PROPERTIES
                LABELS "tilefinch;unit;navigation;tooling" TIMEOUT 30)
            add_test(NAME tilefinch-declarative-refresh-lab-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_declarative_refresh_lab.py
                    $<TARGET_FILE:psp-browser-interactive-lab>
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/http-declarative-refresh)
            set_tests_properties(tilefinch-declarative-refresh-lab-tests PROPERTIES
                LABELS "tilefinch;unit;navigation;security;tooling" TIMEOUT 60)
            add_test(NAME tilefinch-conformance-lab-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_conformance_lab.py
                    $<TARGET_FILE:psp-browser-interactive-lab>)
            set_tests_properties(tilefinch-conformance-lab-tests PROPERTIES
                LABELS "tilefinch;unit;javascript;conformance;tooling" TIMEOUT 120)
        endif()
        add_test(NAME tilefinch-cursor-cadence-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cursor_cadence.py)
        set_tests_properties(tilefinch-cursor-cadence-tests PROPERTIES
            LABELS "tilefinch;unit;input;performance" TIMEOUT 10)
        add_test(NAME tilefinch-ppsspp-network-check-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ppsspp_network_check.py)
        set_tests_properties(tilefinch-ppsspp-network-check-tests PROPERTIES
            LABELS "tilefinch;unit;psp;network;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-ppsspp-shipping-smoke-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ppsspp_shipping_smoke.py)
        set_tests_properties(tilefinch-ppsspp-shipping-smoke-tests PROPERTIES
            LABELS "tilefinch;unit;psp;tooling" TIMEOUT 60)
        add_test(NAME tilefinch-input-timeline-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_input_timeline.py)
        set_tests_properties(tilefinch-input-timeline-tests PROPERTIES
            LABELS "tilefinch;unit;input;performance" TIMEOUT 10)
        if(TARGET tilefinch_bootstrap_bytecode_generator)
            add_test(NAME tilefinch-bootstrap-generated-check
                COMMAND tilefinch_bootstrap_bytecode_generator --check
                    "${TILEFINCH_BOOTSTRAP_SOURCE_DIR}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap.c"
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap_bytecode.c"
                    "${CMAKE_CURRENT_BINARY_DIR}")
            set_tests_properties(tilefinch-bootstrap-generated-check PROPERTIES
                TIMEOUT 30)
            add_test(NAME tilefinch-bootstrap-generator-refusal-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bootstrap_generator_refusals.py
                    $<TARGET_FILE:tilefinch_bootstrap_bytecode_generator>
                    "${TILEFINCH_BOOTSTRAP_SOURCE_DIR}")
            set_tests_properties(tilefinch-bootstrap-generator-refusal-tests
                PROPERTIES LABELS "tilefinch;unit;javascript;bootstrap"
                PROCESSORS 2
                TIMEOUT 120)
        endif()
        add_test(NAME tilefinch-bootstrap-verification-cache-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bootstrap_verification_cache.py)
        set_tests_properties(tilefinch-bootstrap-verification-cache-tests PROPERTIES
            LABELS "tilefinch;unit;bootstrap;tooling"
            TIMEOUT 30)
        add_test(NAME tilefinch-bootstrap-global-owner-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bootstrap_global_owners.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-bootstrap-global-owner-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;bootstrap;architecture"
            TIMEOUT 10)
        # The computed-style registry generates membership, enumeration and
        # the getter's identifiers; this checks what the compiler cannot.
        add_test(NAME tilefinch-computed-style-registry-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_computed_style_registry.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-computed-style-registry-tests
            PROPERTIES LABELS "tilefinch;unit;architecture" TIMEOUT 20)
        add_test(NAME tilefinch-diagnostic-switch-registry-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_diagnostic_switches.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-diagnostic-switch-registry-tests
            PROPERTIES LABELS "tilefinch;unit;architecture" TIMEOUT 20)
        # Validation-log conditionals in engine sources only decrease
        # (cmake/CheckValidationConditionals.cmake); a new report is a
        # probe (src/tf_probe.h).
        add_test(NAME tilefinch-validation-conditional-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_validation_conditionals.py)
        set_tests_properties(tilefinch-validation-conditional-tests
            PROPERTIES LABELS "tilefinch;unit;architecture" TIMEOUT 60)
        add_test(NAME tilefinch-budget-callsite-report-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_budget_callsite_report.py)
        set_tests_properties(tilefinch-budget-callsite-report-tests
            PROPERTIES LABELS "tilefinch;unit;allocator;tooling" TIMEOUT 20)
        add_test(NAME tilefinch-public-tree-hygiene-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_public_tree_hygiene.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-public-tree-hygiene-tests PROPERTIES
            LABELS "tilefinch;unit;release;tooling" TIMEOUT 10)
        add_test(NAME tilefinch-psp-view-migration-tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-psp-view-migration.py")
        set_tests_properties(tilefinch-psp-view-migration-tests PROPERTIES
            LABELS "tilefinch;unit;psp;architecture" TIMEOUT 20)
        # Source scans (about 10 s alone).
        add_test(NAME tilefinch-psp-sdk-contract-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psp_sdk_contracts.py
                ${CMAKE_CURRENT_SOURCE_DIR} PspSdkContractTests)
        set_tests_properties(tilefinch-psp-sdk-contract-tests PROPERTIES
            LABELS "tilefinch;unit;psp;architecture"
            TIMEOUT 60)
        # The PSPLink wrapper cases run the real shell wrapper against mock
        # host tools with wall-clock bounds (a 2 s bridge start, a 5 s
        # readiness wait). Under a loaded -j8 gate its polls starved past
        # them, so it is its own test and reserves half the slots instead of
        # the bounds being raised.
        add_test(NAME tilefinch-psp-sdk-psplink-wrapper-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psp_sdk_contracts.py
                ${CMAKE_CURRENT_SOURCE_DIR} PspLinkWrapperTimingTests)
        set_tests_properties(tilefinch-psp-sdk-psplink-wrapper-tests PROPERTIES
            LABELS "tilefinch;unit;psp;tooling"
            PROCESSORS 4
            TIMEOUT 60)
        add_test(NAME tilefinch-psp-game-stage-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_stage_psp_game.py)
        set_tests_properties(tilefinch-psp-game-stage-tests PROPERTIES
            LABELS "tilefinch;unit;psp;game;tooling"
            TIMEOUT 10)
        add_test(NAME tilefinch-ca-bundle-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ca_bundle.py
                ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(tilefinch-ca-bundle-tests PROPERTIES
            LABELS "tilefinch;unit;security;tls"
            TIMEOUT 10)
    endif()
    tilefinch_add_test_binary(tilefinch-ca-bundle-validate-tests
        tests/test_ca_bundle_validate.c)
    target_link_libraries(tilefinch-ca-bundle-validate-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-ca-bundle-validate-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-ca-bundle-validate-tests
        COMMAND tilefinch-ca-bundle-validate-tests)
    set_tests_properties(tilefinch-ca-bundle-validate-tests PROPERTIES
        LABELS "tilefinch;unit;security;tls" TIMEOUT 15)
    tilefinch_add_test_binary(tilefinch-tests tests/test_tilefinch.c)
    target_link_libraries(tilefinch-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        TILEFINCH_TEST_SANS_FONT="${PSP_BROWSER_SANS_FONT}"
        TILEFINCH_TEST_SERIF_FONT="${PSP_BROWSER_SERIF_FONT}"
        TILEFINCH_TEST_SANS_ITALIC_FONT="${PSP_BROWSER_SANS_ITALIC_FONT}"
        TILEFINCH_TEST_SANS_BOLD_FONT="${PSP_BROWSER_SANS_BOLD_FONT}"
        TILEFINCH_TEST_SERIF_BOLD_FONT="${PSP_BROWSER_SERIF_BOLD_FONT}"
        TILEFINCH_TEST_METRIC_SANS_FONT="${PSP_BROWSER_METRIC_SANS_FONT}"
        TILEFINCH_TEST_METRIC_SANS_BOLD_FONT="${PSP_BROWSER_METRIC_SANS_BOLD_FONT}")

    tilefinch_add_test_binary(tilefinch-gamepad-tests tests/test_gamepad.c)
    target_link_libraries(tilefinch-gamepad-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-gamepad-tests COMMAND tilefinch-gamepad-tests)
    set_tests_properties(tilefinch-gamepad-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;input" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-multiplayer-tests tests/test_multiplayer.c)
    target_link_libraries(tilefinch-multiplayer-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-multiplayer-tests COMMAND tilefinch-multiplayer-tests)
    set_tests_properties(tilefinch-multiplayer-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;network" TIMEOUT 10)
    if(NOT PSP)
        find_program(TILEFINCH_TEST_NODE_EXECUTABLE NAMES node)
        # Treadline's Node tests. Without node they are still registered,
        # as tests that report Skipped (exit 77), so a host without node
        # shows the missing coverage instead of silently running fewer tests.
        function(tilefinch_add_node_test name script)
            cmake_parse_arguments(NODE_TEST "" "TIMEOUT;LABELS"
                "NODE_ARGS;ARGS" ${ARGN})
            if(TILEFINCH_TEST_NODE_EXECUTABLE)
                add_test(NAME ${name}
                    COMMAND ${TILEFINCH_TEST_NODE_EXECUTABLE} ${NODE_TEST_NODE_ARGS}
                        ${CMAKE_CURRENT_SOURCE_DIR}/tests/${script}
                        ${NODE_TEST_ARGS})
            else()
                add_test(NAME ${name}
                    COMMAND ${Python3_EXECUTABLE} -c
                        "import sys; print('SKIP: node was not found when CMake configured this tree'); sys.exit(77)")
            endif()
            set_tests_properties(${name} PROPERTIES
                LABELS "${NODE_TEST_LABELS}" TIMEOUT ${NODE_TEST_TIMEOUT}
                SKIP_RETURN_CODE 77)
        endfunction()
        tilefinch_add_node_test(tilefinch-treadline-web-multiplayer-tests
            test_treadline_web_multiplayer.js
            LABELS "tilefinch;unit;javascript;network;game" TIMEOUT 10)
        # index.html ends the "Starting..." wait when a game script fails
        # to load (its element's error event).
        tilefinch_add_node_test(tilefinch-treadline-boot-failure-tests
            test_treadline_boot_failure.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-camera-motion-tests
            test_treadline_camera_motion.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-ai-queue-tests
            test_treadline_ai_queue.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-bank-windup-tests
            test_treadline_bank_windup.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-engine-voice-tests
            test_treadline_engine_voice.js
            LABELS "tilefinch;unit;javascript;game;audio" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-audio-param-tests
            test_treadline_audio_params.js
            LABELS "tilefinch;unit;javascript;game;audio" TIMEOUT 10)
        # Browser Web Audio automation rules (curve overlap), which the
        # bootstrap subset does not enforce.
        tilefinch_add_node_test(tilefinch-treadline-audio-automation-tests
            test_treadline_audio_automation.js
            LABELS "tilefinch;unit;javascript;game;audio" TIMEOUT 60)
        tilefinch_add_node_test(tilefinch-treadline-tiny-query-tests
            test_treadline_tiny_queries.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-ray-query-tests
            test_treadline_ray_queries.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-objective-instance-tests
            test_treadline_objective_instances.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        tilefinch_add_node_test(tilefinch-treadline-retained-effect-tests
            test_treadline_retained_effects.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 30)
        tilefinch_add_node_test(tilefinch-treadline-partial-route-tests
            test_treadline_partial_routes.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 30)
        tilefinch_add_node_test(tilefinch-treadline-optional-admission-tests
            test_treadline_optional_admission.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 30)
        tilefinch_add_node_test(tilefinch-treadline-tank-tail-tests
            test_treadline_tank_tail.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 30)
        tilefinch_add_node_test(tilefinch-treadline-hazard-query-tests
            test_treadline_hazard_queries.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 30)
        # Page-URL switches: seed= only in qualification runs, whole names.
        tilefinch_add_node_test(tilefinch-treadline-url-switch-tests
            test_treadline_url_switches.js
            LABELS "tilefinch;unit;javascript;game" TIMEOUT 10)
        # Adaptive music: state machine, scheduling bounds, effect
        # priority, settings and determinism on the shipped scripts.
        tilefinch_add_node_test(tilefinch-treadline-music-tests
            test_treadline_music.js
            NODE_ARGS --expose-gc --no-concurrent-recompilation
            LABELS "tilefinch;unit;javascript;game;audio" TIMEOUT 60)
        # The same recorded commands replayed through the real mixer.
        tilefinch_add_node_test(tilefinch-treadline-music-render-tests
            test_treadline_music_render.js
            ARGS $<TARGET_FILE:tilefinch-game-audio-render>
                ${CMAKE_CURRENT_BINARY_DIR}/treadline-music-render
            LABELS "tilefinch;unit;javascript;game;audio" TIMEOUT 60)
    endif()

    tilefinch_add_test_binary(tilefinch-xmb-redirect-policy-tests
        tests/test_xmb_redirect_policy.c
        src/xmb_redirect_policy.c)
    target_include_directories(tilefinch-xmb-redirect-policy-tests PRIVATE
        include internal/include)
    add_test(NAME tilefinch-xmb-redirect-policy-tests
        COMMAND tilefinch-xmb-redirect-policy-tests)
    set_tests_properties(tilefinch-xmb-redirect-policy-tests PROPERTIES
        LABELS "tilefinch;unit;psp;xmb" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-layout-tests tests/test_layout.c)
    target_link_libraries(tilefinch-layout-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-layout-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        TILEFINCH_TEST_SANS_FONT="${PSP_BROWSER_SANS_FONT}"
        TILEFINCH_TEST_SERIF_FONT="${PSP_BROWSER_SERIF_FONT}"
        TILEFINCH_TEST_SANS_ITALIC_FONT="${PSP_BROWSER_SANS_ITALIC_FONT}"
        TILEFINCH_TEST_SANS_BOLD_FONT="${PSP_BROWSER_SANS_BOLD_FONT}"
        TILEFINCH_TEST_SERIF_BOLD_FONT="${PSP_BROWSER_SERIF_BOLD_FONT}"
        TILEFINCH_TEST_METRIC_SANS_FONT="${PSP_BROWSER_METRIC_SANS_FONT}"
        TILEFINCH_TEST_METRIC_SANS_BOLD_FONT="${PSP_BROWSER_METRIC_SANS_BOLD_FONT}")

    tilefinch_add_test_binary(tilefinch-text-bidi-tests tests/test_text_bidi.c)
    target_link_libraries(tilefinch-text-bidi-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-text-bidi-tests COMMAND tilefinch-text-bidi-tests)
    set_tests_properties(tilefinch-text-bidi-tests PROPERTIES
        LABELS "tilefinch;unit;layout;unicode" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-paint-image-geometry-tests
        tests/test_paint_image_geometry.c)
    target_link_libraries(tilefinch-paint-image-geometry-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-paint-image-geometry-tests
        COMMAND tilefinch-paint-image-geometry-tests)
    set_tests_properties(tilefinch-paint-image-geometry-tests PROPERTIES
        LABELS "tilefinch;unit;layout;image" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-svg-raster-parity-tests
        tests/test_svg_raster_parity.c)
    target_link_libraries(tilefinch-svg-raster-parity-tests PRIVATE
        tilefinch_core)
    target_compile_definitions(tilefinch-svg-raster-parity-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-svg-raster-parity-tests
        COMMAND tilefinch-svg-raster-parity-tests)
    set_tests_properties(tilefinch-svg-raster-parity-tests PROPERTIES
        LABELS "tilefinch;unit;image" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-media-mp4-tests tests/test_media_mp4.c)
    target_link_libraries(tilefinch-media-mp4-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-media-mp4-tests PRIVATE
        TILEFINCH_TEST_MEDIA_FIXTURE_240="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/psp-media/baseline-320x240.mp4"
        TILEFINCH_TEST_MEDIA_FIXTURE_360="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/psp-media/main-640x360.mp4")
    add_test(NAME tilefinch-media-mp4-tests COMMAND tilefinch-media-mp4-tests)
    set_tests_properties(tilefinch-media-mp4-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-swdec-ts-tests
        tests/test_swdec_ts.c src/swdec/swdec_ts.c)
    target_include_directories(tilefinch-swdec-ts-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/swdec)
    add_test(NAME tilefinch-swdec-ts-tests COMMAND tilefinch-swdec-ts-tests)
    set_tests_properties(tilefinch-swdec-ts-tests PROPERTIES
        LABELS "tilefinch;unit;media;parser" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-swdec-bounds-tests tests/test_swdec_bounds.c)
    target_include_directories(tilefinch-swdec-bounds-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/swdec)
    add_test(NAME tilefinch-swdec-bounds-tests
        COMMAND tilefinch-swdec-bounds-tests)
    set_tests_properties(tilefinch-swdec-bounds-tests PROPERTIES
        LABELS "tilefinch;unit;media;security" TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-swdec-fmp4-sizing-tests
        tests/test_swdec_fmp4_sizing.c)
    target_link_libraries(tilefinch-swdec-fmp4-sizing-tests PRIVATE
        tilefinch_core)
    target_include_directories(tilefinch-swdec-fmp4-sizing-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/swdec)
    add_test(NAME tilefinch-swdec-fmp4-sizing-tests
        COMMAND tilefinch-swdec-fmp4-sizing-tests)
    set_tests_properties(tilefinch-swdec-fmp4-sizing-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-media-seek-prime-tests
        tests/test_media_seek_prime.c)
    target_link_libraries(tilefinch-media-seek-prime-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-seek-prime-tests
        COMMAND tilefinch-media-seek-prime-tests)
    set_tests_properties(tilefinch-media-seek-prime-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-swdec-sync-tests
        tests/test_swdec_sync.c src/swdec/swdec_csc.c)
    target_include_directories(tilefinch-swdec-sync-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/swdec)
    target_link_libraries(tilefinch-swdec-sync-tests PRIVATE Threads::Threads)
    add_test(NAME tilefinch-swdec-sync-tests
        COMMAND tilefinch-swdec-sync-tests)
    set_tests_properties(tilefinch-swdec-sync-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-media-candidates-tests
        tests/test_media_candidates.c)
    target_link_libraries(tilefinch-media-candidates-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-candidates-tests
        COMMAND tilefinch-media-candidates-tests)
    set_tests_properties(tilefinch-media-candidates-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-media-failure-message-tests
        tests/test_media_failure_message.c)
    target_link_libraries(tilefinch-media-failure-message-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-failure-message-tests
        COMMAND tilefinch-media-failure-message-tests)
    set_tests_properties(tilefinch-media-failure-message-tests PROPERTIES
        LABELS "tilefinch;unit;media;ui" TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-media-open-memory-tests
        tests/test_media_open_memory.c)
    target_link_libraries(tilefinch-media-open-memory-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-media-open-memory-tests COMMAND tilefinch-media-open-memory-tests)
    set_tests_properties(tilefinch-media-open-memory-tests PROPERTIES
        LABELS "tilefinch;unit;media;memory;state" TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-media-hls-tests tests/test_media_hls.c)
    target_link_libraries(tilefinch-media-hls-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-media-hls-tests COMMAND tilefinch-media-hls-tests)
    set_tests_properties(tilefinch-media-hls-tests PROPERTIES
        LABELS "tilefinch;unit;media;network;parser" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-media-mp3-tests tests/test_media_mp3.c)
    target_link_libraries(tilefinch-media-mp3-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-media-mp3-tests PRIVATE
        TILEFINCH_MP3_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/media-mp3")
    add_test(NAME tilefinch-media-mp3-tests COMMAND tilefinch-media-mp3-tests)
    set_tests_properties(tilefinch-media-mp3-tests PROPERTIES
        LABELS "tilefinch;unit;media;network;parser" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-media-worker-request-tests
        tests/test_media_worker_request.c)
    target_link_libraries(tilefinch-media-worker-request-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-worker-request-tests
        COMMAND tilefinch-media-worker-request-tests)
    set_tests_properties(tilefinch-media-worker-request-tests PROPERTIES
        LABELS "tilefinch;unit;media;network;security" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-psp-hls-gzip-tests
        tests/test_psp_hls_gzip.c src/psp_hls_gzip.c)
    target_include_directories(tilefinch-psp-hls-gzip-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-psp-hls-gzip-tests PRIVATE
        tilefinch_core ZLIB::ZLIB)
    add_test(NAME tilefinch-psp-hls-gzip-tests
        COMMAND tilefinch-psp-hls-gzip-tests)
    set_tests_properties(tilefinch-psp-hls-gzip-tests PROPERTIES
        LABELS "tilefinch;unit;media;network;compression" TIMEOUT 30)
    # Includes src/psp_media_hls.c with the worker entry points scripted.
    tilefinch_add_test_binary(tilefinch-psp-media-hls-transport-tests
        tests/test_psp_media_hls_transport.c src/psp_hls_gzip.c)
    target_include_directories(tilefinch-psp-media-hls-transport-tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-psp-media-hls-transport-tests PRIVATE
        tilefinch_core ZLIB::ZLIB)
    add_test(NAME tilefinch-psp-media-hls-transport-tests
        COMMAND tilefinch-psp-media-hls-transport-tests)
    set_tests_properties(tilefinch-psp-media-hls-transport-tests PROPERTIES
        LABELS "tilefinch;unit;media;network" TIMEOUT 30)
    # Includes src/media_http.c with the background worker scripted, so a
    # test decides how much of each window has arrived before every read.
    tilefinch_add_test_binary(tilefinch-media-http-window-tests
        tests/test_media_http_windows.c)
    target_include_directories(tilefinch-media-http-window-tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-media-http-window-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-http-window-tests
        COMMAND tilefinch-media-http-window-tests)
    set_tests_properties(tilefinch-media-http-window-tests PROPERTIES
        LABELS "tilefinch;unit;media;network" TIMEOUT 60)
    # A recorded HLS stream and MP4 replayed through the PSP media path
    # (psp_media_hls.c over the background-transport replay lane, the probe
    # and the range source) with no network.
    tilefinch_add_test_binary(tilefinch-trace-media-replay-tests
        tests/test_trace_media_replay.c src/media_replay_check.c
        src/psp_media_hls.c src/psp_hls_gzip.c)
    target_include_directories(tilefinch-trace-media-replay-tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-trace-media-replay-tests PRIVATE
        tilefinch_core ZLIB::ZLIB)
    add_test(NAME tilefinch-trace-media-replay-tests
        COMMAND tilefinch-trace-media-replay-tests
            ${CMAKE_CURRENT_BINARY_DIR}/trace-media-replay-fixture
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/psp-media/baseline-320x240.mp4)
    set_tests_properties(tilefinch-trace-media-replay-tests PROPERTIES
        LABELS "tilefinch;unit;media;network;trace" TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-feed-view-tests tests/test_feed_view.c)
    target_link_libraries(tilefinch-feed-view-tests PRIVATE tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-feed-view-tests COMMAND tilefinch-feed-view-tests)
    set_tests_properties(tilefinch-feed-view-tests PROPERTIES
        LABELS "tilefinch;unit;reader;navigation" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-reader-mode-tests tests/test_reader_mode.c)
    target_link_libraries(tilefinch-reader-mode-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-reader-mode-tests COMMAND tilefinch-reader-mode-tests)
    set_tests_properties(tilefinch-reader-mode-tests PROPERTIES
        LABELS "tilefinch;unit;reader;performance" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-host-media-timing-tests
        tests/test_host_media_timing.c)
    add_test(NAME tilefinch-host-media-timing-tests
        COMMAND tilefinch-host-media-timing-tests)
    set_tests_properties(tilefinch-host-media-timing-tests PROPERTIES
        LABELS "tilefinch;unit;media" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-media-promotion-tests
        tests/test_media_promotion.c)
    target_include_directories(tilefinch-media-promotion-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-media-promotion-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-promotion-tests
        COMMAND tilefinch-media-promotion-tests)
    set_tests_properties(tilefinch-media-promotion-tests PROPERTIES
        LABELS "tilefinch;unit;media;psp;promotion;memory" TIMEOUT 10)
    # This advances virtual media time and finishes in milliseconds, but it is
    # deliberately absent from CTest and every default build/test lane. Run
    # only when sustained cadence policy is the subject of the milestone.
    add_custom_target(tilefinch-occasional-media-timing
        COMMAND $<TARGET_FILE:tilefinch-host-media-timing-tests>
            --one-hour-simulation
        DEPENDS tilefinch-host-media-timing-tests
        COMMENT "Running opt-in one-hour virtual media timing simulation"
        VERBATIM)
    tilefinch_add_test_binary(tilefinch-media-dom-tests tests/test_media_dom.c)
    target_link_libraries(tilefinch-media-dom-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-media-dom-tests COMMAND tilefinch-media-dom-tests)
    set_tests_properties(tilefinch-media-dom-tests PROPERTIES
        LABELS "tilefinch;unit;media;javascript" TIMEOUT 30)

    function(tilefinch_add_unit_suite test_name)
        if(ARGC GREATER 1)
            add_test(NAME ${test_name}
                COMMAND tilefinch-tests --filter ${ARGV1})
        else()
            add_test(NAME ${test_name} COMMAND tilefinch-tests)
        endif()
        set_tests_properties(${test_name} PROPERTIES
            LABELS "tilefinch;unit"
            TIMEOUT 120)
    endfunction()

    # Keep the aggregate executable/CLI for compatibility, but do not register
    # it in default CTest: the three suites below cover the same inventory and
    # would otherwise make every large test run twice.
    tilefinch_add_unit_suite(tilefinch-foundation-tests foundation)
    tilefinch_add_unit_suite(tilefinch-web-runtime-tests web-runtime)
    tilefinch_add_unit_suite(tilefinch-scroller-focus-tests scroller-focus)
    add_test(NAME tilefinch-layout-tests COMMAND tilefinch-layout-tests)
    set_tests_properties(tilefinch-layout-tests PROPERTIES
        LABELS "tilefinch;unit"
        TIMEOUT 120)
    # Every retained style a reused build serves equals a resolution straight
    # from the sheet on the invalidation fixtures, and a planted miss is
    # reported; so is every value the other style caches serve, each with
    # its own planted miss (TILEFINCH_TRACE_INVALIDATION_VERIFY=1, host
    # trace code compiled out with PSP_BROWSER_DISABLE_TRACE).
    if(NOT PSP_BROWSER_DISABLE_TRACE)
        add_test(NAME tilefinch-invalidation-verify-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_invalidation_verify.py
                $<TARGET_FILE:tilefinch-layout-tests>
                $<TARGET_FILE:tilefinch-browser-engine-tests>)
        set_tests_properties(tilefinch-invalidation-verify-tests PROPERTIES
            LABELS "tilefinch;unit;style"
            TIMEOUT 120)
    endif()
    # The facts the bridge records on each mutation record agree with the
    # table that defines them, and every reader that decides by them finds
    # what walking the records finds, across the web runtime suite
    # (TILEFINCH_TRACE_MUTATION_FACTS=abort, host trace code compiled out
    # with PSP_BROWSER_DISABLE_TRACE).
    if(NOT PSP_BROWSER_DISABLE_TRACE)
        add_test(NAME tilefinch-mutation-facts-tests
            COMMAND ${CMAKE_COMMAND} -E env
                TILEFINCH_TRACE_MUTATION_FACTS=abort
                $<TARGET_FILE:tilefinch-tests> --filter web-runtime)
        set_tests_properties(tilefinch-mutation-facts-tests PROPERTIES
            LABELS "tilefinch;unit;style"
            TIMEOUT 120)
    endif()

    tilefinch_add_test_binary(tilefinch-url-tests tests/test_url.c)
    target_link_libraries(tilefinch-url-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-url-tests COMMAND tilefinch-url-tests)
    set_tests_properties(tilefinch-url-tests PROPERTIES
        LABELS "tilefinch;unit;security"
        TIMEOUT 30)

    # Per-site storage: RAM allowances and growth, the Memory Stick offer,
    # both stick tiers across a reboot, torn logs and compaction.
    tilefinch_add_test_binary(tilefinch-session-site-storage-tests
        tests/test_session_site_storage.c)
    target_link_libraries(tilefinch-session-site-storage-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-session-site-storage-tests
        COMMAND tilefinch-session-site-storage-tests)
    set_tests_properties(tilefinch-session-site-storage-tests PROPERTIES
        LABELS "tilefinch;unit;storage"
        TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-session-security-tests
        tests/test_session_security.c)
    target_link_libraries(tilefinch-session-security-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-session-security-tests
        COMMAND tilefinch-session-security-tests)
    set_tests_properties(tilefinch-session-security-tests PROPERTIES
        LABELS "tilefinch;unit;security"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-content-security-policy-tests
        tests/test_content_security_policy.c)
    target_link_libraries(tilefinch-content-security-policy-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-content-security-policy-tests
        COMMAND tilefinch-content-security-policy-tests)
    set_tests_properties(tilefinch-content-security-policy-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-csp-page-tests
        tests/test_csp_pages.c)
    target_link_libraries(tilefinch-csp-page-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-csp-page-tests
        COMMAND tilefinch-csp-page-tests)
    set_tests_properties(tilefinch-csp-page-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform"
        ENVIRONMENT "TILEFINCH_TEST_SCRATCH_DIR=${CMAKE_BINARY_DIR}/test-scratch"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-document-write-tests
        tests/test_document_write_scripts.c)
    target_link_libraries(tilefinch-document-write-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-document-write-tests
        COMMAND tilefinch-document-write-tests)
    set_tests_properties(tilefinch-document-write-tests PROPERTIES
        LABELS "tilefinch;unit;web-platform"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-script-error-event-tests
        tests/test_script_error_events.c)
    target_link_libraries(tilefinch-script-error-event-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-script-error-event-tests
        COMMAND tilefinch-script-error-event-tests)
    set_tests_properties(tilefinch-script-error-event-tests PROPERTIES
        LABELS "tilefinch;unit;web-platform"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-resource-integrity-tests
        tests/test_resource_integrity.c)
    target_link_libraries(tilefinch-resource-integrity-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-resource-integrity-tests
        COMMAND tilefinch-resource-integrity-tests)
    set_tests_properties(tilefinch-resource-integrity-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-frame-sandbox-tests
        tests/test_frame_sandbox.c)
    target_link_libraries(tilefinch-frame-sandbox-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-frame-sandbox-tests
        COMMAND tilefinch-frame-sandbox-tests)
    set_tests_properties(tilefinch-frame-sandbox-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform"
        TIMEOUT 30)

    # Semantic proof for the Allegrex bignum core in
    # patches/mbedtls-3.6.6-psp-bnmul.patch. Pure arithmetic, no
    # dependencies: it models the maddu accumulator and compares it limb
    # for limb with both portable mbed TLS MULADDC cores. Runs on every
    # host build, including this one, which does not link that patch --
    # the point is to catch a wrong carry before a device build exists.
    tilefinch_add_test_binary(tilefinch-bn-mul-allegrex-tests
        tests/test_bn_mul_allegrex.c)
    add_test(NAME tilefinch-bn-mul-allegrex-tests
        COMMAND tilefinch-bn-mul-allegrex-tests)
    set_tests_properties(tilefinch-bn-mul-allegrex-tests PROPERTIES
        LABELS "tilefinch;unit;security;psp;tls"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-update-tests tests/test_update.c)
    target_link_libraries(tilefinch-update-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-update-tests COMMAND tilefinch-update-tests)
    set_tests_properties(tilefinch-update-tests PROPERTIES
        LABELS "tilefinch;unit;security;update"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-voice-component-tests
        tests/test_voice_component.c)
    target_link_libraries(tilefinch-voice-component-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-voice-component-tests
        COMMAND tilefinch-voice-component-tests)
    set_tests_properties(tilefinch-voice-component-tests PROPERTIES
        LABELS "tilefinch;unit;psp;update;storage;security"
        TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-component-session-tests
        tests/test_component_session.c)
    target_link_libraries(tilefinch-component-session-tests
        PRIVATE tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-component-session-tests
        COMMAND tilefinch-component-session-tests)
    set_tests_properties(tilefinch-component-session-tests PROPERTIES
        LABELS "tilefinch;unit;update;storage;lifecycle" TIMEOUT 30)
    # The session source is compiled in with its host-only identity seam so
    # unsigned fixture packs exercise the real install/re-attach path.
    tilefinch_add_test_binary(tilefinch-glyph-component-tests
        tests/test_glyph_component.c src/psp_glyph_component_session.c)
    target_link_libraries(tilefinch-glyph-component-tests
        PRIVATE tilefinch_core tilefinch_psp_ui tilefinch_device_view)
    target_compile_definitions(tilefinch-glyph-component-tests PRIVATE
        TILEFINCH_GLYPH_SESSION_TEST_SEAM=1
        TILEFINCH_TEST_SANS_FONT="${PSP_BROWSER_SANS_FONT}"
        TILEFINCH_TEST_SANS_BOLD_FONT="${PSP_BROWSER_SANS_BOLD_FONT}"
        TILEFINCH_TEST_PSP_SANS_FONT="${PSP_BROWSER_PSP_SANS_FONT}")
    add_test(NAME tilefinch-glyph-component-tests
        COMMAND tilefinch-glyph-component-tests)
    set_tests_properties(tilefinch-glyph-component-tests PROPERTIES
        LABELS "tilefinch;unit;font;storage;security"
        TIMEOUT 30)
    # Signing-ceremony rehearsal against the real embedded root. Skips
    # (exit 77) unless the build embeds an update root and the rehearsal
    # artifact paths are supplied via TILEFINCH_PROOF_* environment
    # variables; see docs/RELEASE_PROCESS.md.
    tilefinch_add_test_binary(tilefinch-update-root-proof-tests
        tests/test_update_root_proof.c)
    target_link_libraries(tilefinch-update-root-proof-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-update-root-proof-tests
        COMMAND tilefinch-update-root-proof-tests)
    set_tests_properties(tilefinch-update-root-proof-tests PROPERTIES
        LABELS "tilefinch;security;update;release"
        SKIP_RETURN_CODE 77
        TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-component-store-tests
        tests/test_component_store.c)
    target_link_libraries(tilefinch-component-store-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-component-store-tests
        COMMAND tilefinch-component-store-tests)
    set_tests_properties(tilefinch-component-store-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp;update"
        TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-install-path-tests tests/test_install_paths.c)
    target_link_libraries(tilefinch-install-path-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-install-path-tests
        COMMAND tilefinch-install-path-tests)
    set_tests_properties(tilefinch-install-path-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp;update"
        TIMEOUT 10)
    add_test(NAME tilefinch-update-tool-tests
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_update_tool.py")
    set_tests_properties(tilefinch-update-tool-tests PROPERTIES
        LABELS "tilefinch;unit;security;update;tooling"
        TIMEOUT 30)
    if(NOT PSP)
        # The recorded update route (scripts/make-update-replay.py): a keyed
        # trace through replay, the signed client and the installer.
        tilefinch_add_test_binary(tilefinch-update-replay-probe
            tests/update_replay_probe.c)
        target_link_libraries(tilefinch-update-replay-probe
            PRIVATE tilefinch_core)
        add_test(NAME tilefinch-update-replay-route-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_update_replay_route.py"
                    $<TARGET_FILE:tilefinch-update-replay-probe>)
        set_tests_properties(tilefinch-update-replay-route-tests PROPERTIES
            LABELS "tilefinch;unit;security;update;tooling"
            TIMEOUT 60
            SKIP_RETURN_CODE 77)
        add_test(NAME tilefinch-local-update-server-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_local_update_server.py")
        set_tests_properties(tilefinch-local-update-server-tests PROPERTIES
            LABELS "tilefinch;unit;security;update;tooling;network"
            TIMEOUT 30
            SKIP_RETURN_CODE 77)
        # An aborted HTTP/2 redirect stream keeps its connection usable
        # (a loopback Node HTTP/2 server; Skipped without node or openssl).
        tilefinch_add_test_binary(tilefinch-http2-redirect-probe
            tests/http2_redirect_probe.c)
        target_link_libraries(tilefinch-http2-redirect-probe
            PRIVATE tilefinch_core)
        add_test(NAME tilefinch-http2-redirect-reuse-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_http2_redirect_reuse.py"
                    $<TARGET_FILE:tilefinch-http2-redirect-probe>
                    "${TILEFINCH_TEST_NODE_EXECUTABLE}")
        set_tests_properties(tilefinch-http2-redirect-reuse-tests PROPERTIES
            LABELS "tilefinch;unit;network"
            TIMEOUT 60
            SKIP_RETURN_CODE 77)
        # So does a rejected HTTP error response (same server and driver).
        tilefinch_add_test_binary(tilefinch-http2-error-reuse-probe
            tests/http2_error_reuse_probe.c)
        target_link_libraries(tilefinch-http2-error-reuse-probe
            PRIVATE tilefinch_core)
        add_test(NAME tilefinch-http2-error-reuse-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_http2_redirect_reuse.py"
                    $<TARGET_FILE:tilefinch-http2-error-reuse-probe>
                    "${TILEFINCH_TEST_NODE_EXECUTABLE}" error)
        set_tests_properties(tilefinch-http2-error-reuse-tests PROPERTIES
            LABELS "tilefinch;unit;network"
            TIMEOUT 60
            SKIP_RETURN_CODE 77)
    endif()

    tilefinch_add_test_binary(tilefinch-session-persistence-tests
        tests/test_session_persistence.c)
    target_link_libraries(tilefinch-session-persistence-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-session-persistence-tests
        COMMAND tilefinch-session-persistence-tests)
    set_tests_properties(tilefinch-session-persistence-tests PROPERTIES
        LABELS "tilefinch;unit;session"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-youtube-login-tests tests/test_youtube_login.c)
    target_link_libraries(tilefinch-youtube-login-tests PRIVATE tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-youtube-login-tests COMMAND tilefinch-youtube-login-tests)
    set_tests_properties(tilefinch-youtube-login-tests PROPERTIES LABELS "tilefinch;unit;session;youtube" TIMEOUT 30)
    add_test(NAME tilefinch-youtube-login-journey COMMAND tilefinch-browser-engine-tests --youtube-login-journey)
    set_tests_properties(tilefinch-youtube-login-journey PROPERTIES LABELS "tilefinch;journey;youtube" TIMEOUT 60)
    add_test(NAME tilefinch-youtube-navigation-journey COMMAND tilefinch-browser-engine-tests --youtube-navigation-journey)
    set_tests_properties(tilefinch-youtube-navigation-journey PROPERTIES LABELS "tilefinch;journey;youtube" TIMEOUT 60)
    add_test(NAME tilefinch-youtube-page-data-tests COMMAND tilefinch-browser-engine-tests --youtube-page-data-only)
    set_tests_properties(tilefinch-youtube-page-data-tests PROPERTIES LABELS "tilefinch;unit;youtube" TIMEOUT 60)
    # Contents links and Find laid out only through their target.
    add_test(NAME tilefinch-layout-jump-tests COMMAND tilefinch-browser-engine-tests --layout-jump-only)
    set_tests_properties(tilefinch-layout-jump-tests PROPERTIES LABELS "tilefinch;unit;layout;navigation" TIMEOUT 60)
    add_test(NAME tilefinch-basic-view-journey COMMAND tilefinch-browser-engine-tests --basic-ux-only)
    set_tests_properties(tilefinch-basic-view-journey PROPERTIES LABELS "tilefinch;journey;navigation" TIMEOUT 30)

    # Cross-boot TLS session store (docs/engineering/PSP_TRANSPORT.md).
    # Pure data plus file I/O; does
    # not link curl or Mbed TLS. Covers the round-trip, corruption -> miss,
    # LRU eviction, expiry/wrong-RTC pruning, over-cap skip, and the
    # store-version and crypto-pin mismatch gates.
    tilefinch_add_test_binary(tilefinch-tls-session-store-tests
        tests/test_tls_session_store.c)
    target_link_libraries(tilefinch-tls-session-store-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-tls-session-store-tests
        COMMAND tilefinch-tls-session-store-tests)
    set_tests_properties(tilefinch-tls-session-store-tests PROPERTIES
        LABELS "tilefinch;unit;session;tls"
        TIMEOUT 30)

    # Speculative preconnect (docs/engineering/PSP_TRANSPORT.md): the
    # pure dwell/eligibility state machine -- one outstanding, ~300 ms dwell,
    # cancel-on-focus-change, gated on network-ready/not-quiescing -- plus the
    # transport API's callable/inert-safe accounting (started/reused/cancelled).
    tilefinch_add_test_binary(tilefinch-fetch-preconnect-tests
        tests/test_fetch_preconnect.c)
    target_link_libraries(tilefinch-fetch-preconnect-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-fetch-preconnect-tests
        COMMAND tilefinch-fetch-preconnect-tests)
    set_tests_properties(tilefinch-fetch-preconnect-tests PROPERTIES
        LABELS "tilefinch;unit;fetch;tls"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-fetch-stream-scheduler-tests
        tests/test_fetch_stream_scheduler.c)
    target_link_libraries(tilefinch-fetch-stream-scheduler-tests
        PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-fetch-stream-scheduler-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-fetch-stream-scheduler-tests
        COMMAND tilefinch-fetch-stream-scheduler-tests)
    set_tests_properties(tilefinch-fetch-stream-scheduler-tests PROPERTIES
        LABELS "tilefinch;unit;network;streaming"
        TIMEOUT 30)

    if(NOT PSP)
        tilefinch_add_test_binary(tilefinch-fetch-peer-tests tests/test_fetch_peer.c)
        target_link_libraries(tilefinch-fetch-peer-tests PRIVATE tilefinch_core)
        add_test(NAME tilefinch-fetch-peer-tests COMMAND tilefinch-fetch-peer-tests)
        set_tests_properties(tilefinch-fetch-peer-tests PROPERTIES LABELS "tilefinch;unit;network")

        tilefinch_add_test_binary(tilefinch-fetch-trace-disabled-tests
            tests/test_fetch_trace_disabled.c src/fetch.c
            ${PSP_BROWSER_TRANSPORT_UNIT_SOURCES})
        target_compile_definitions(tilefinch-fetch-trace-disabled-tests PRIVATE
            TILEFINCH_NO_FETCH_TRACE=1)
        target_include_directories(tilefinch-fetch-trace-disabled-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(tilefinch-fetch-trace-disabled-tests PRIVATE
            tilefinch_core)
        add_test(NAME tilefinch-fetch-trace-disabled-tests
            COMMAND tilefinch-fetch-trace-disabled-tests)
        set_tests_properties(tilefinch-fetch-trace-disabled-tests PROPERTIES
            LABELS "tilefinch;unit;network;size" TIMEOUT 10)
    endif()

    tilefinch_add_test_binary(tilefinch-style-index-tests tests/test_style_index.c)
    target_link_libraries(tilefinch-style-index-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-style-index-tests COMMAND tilefinch-style-index-tests)
    set_tests_properties(tilefinch-style-index-tests PROPERTIES
        LABELS "tilefinch;unit;style;performance"
        TIMEOUT 30)
    # The same bounds on the stylesheet's work counts with the cache
    # checkers on: a check's recomputation is not counted as the page's.
    if(NOT PSP_BROWSER_DISABLE_TRACE)
        add_test(NAME tilefinch-style-index-verify-tests
            COMMAND tilefinch-style-index-tests)
        set_tests_properties(tilefinch-style-index-verify-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_INVALIDATION_VERIFY=1"
            LABELS "tilefinch;unit;style;performance"
            TIMEOUT 60)
    endif()

    tilefinch_add_test_binary(tilefinch-navigation-load-tests
        tests/test_navigation_load.c)
    target_link_libraries(tilefinch-navigation-load-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-navigation-load-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-navigation-load-tests
        COMMAND tilefinch-navigation-load-tests)
    set_tests_properties(tilefinch-navigation-load-tests PROPERTIES
        LABELS "tilefinch;unit;network;streaming;navigation"
        # This executable compares real background-transport deadlines with
        # parser watchdog time. A counting clock cannot model its independent
        # worker; parallel CPU-heavy fixtures inflate the wall-time ratchet.
        RUN_SERIAL TRUE TIMEOUT 30)
    # In-place sheet changes equal a whole-sheet rebuild on the fixtures
    # that drive them (TILEFINCH_TRACE_STYLE_APPEND_VERIFY=1). The verifier
    # is host trace code, compiled out with PSP_BROWSER_DISABLE_TRACE.
    if(NOT PSP_BROWSER_DISABLE_TRACE)
        add_test(NAME tilefinch-style-append-verify-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_style_append_verify.py
                $<TARGET_FILE:tilefinch-navigation-load-tests>)
        set_tests_properties(tilefinch-style-append-verify-tests PROPERTIES
            LABELS "tilefinch;unit;style;navigation"
            TIMEOUT 60)
    endif()

    tilefinch_add_test_binary(tilefinch-browser-engine-tests
        tests/test_browser_engine.c
        src/screenshot_png.c
        src/psp_input_page_media.c
        tests/test_browser_engine_journeys.c
        tests/test_browser_engine_interruptions.c
        tests/test_browser_engine_cleanups.c
        tests/test_browser_engine_image_budget.c
        tests/test_cooperate_boundaries.c)
    tilefinch_add_test_binary(tilefinch-memory-pressure-tests tests/test_memory_pressure.c)
    target_link_libraries(tilefinch-memory-pressure-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-memory-pressure-tests
        COMMAND tilefinch-memory-pressure-tests --init --cases 1,2,3,4,5,6,7,8)
    add_test(NAME tilefinch-memory-pressure-tests-dom
        COMMAND tilefinch-memory-pressure-tests --cases 9)
    add_test(NAME tilefinch-memory-pressure-tests-nav-0
        COMMAND tilefinch-memory-pressure-tests --stride 0 0 4)
    add_test(NAME tilefinch-memory-pressure-tests-nav-1
        COMMAND tilefinch-memory-pressure-tests --stride 0 1 4)
    add_test(NAME tilefinch-memory-pressure-tests-nav-2
        COMMAND tilefinch-memory-pressure-tests --stride 0 2 4)
    add_test(NAME tilefinch-memory-pressure-tests-nav-3
        COMMAND tilefinch-memory-pressure-tests --stride 0 3 4)
    set_tests_properties(
        tilefinch-memory-pressure-tests
        tilefinch-memory-pressure-tests-dom
        tilefinch-memory-pressure-tests-nav-0
        tilefinch-memory-pressure-tests-nav-1
        tilefinch-memory-pressure-tests-nav-2
        tilefinch-memory-pressure-tests-nav-3
        PROPERTIES
        LABELS "tilefinch;unit;allocator;lifecycle;sanitizer" TIMEOUT 240)
    target_link_libraries(tilefinch-browser-engine-tests PRIVATE tilefinch_core tilefinch_psp_ui tilefinch_device_view)
    target_compile_definitions(tilefinch-browser-engine-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-browser-engine-tests
        COMMAND tilefinch-browser-engine-tests)
    set_tests_properties(tilefinch-browser-engine-tests PROPERTIES
        LABELS "tilefinch;unit;architecture;lifecycle"
        ENVIRONMENT "TILEFINCH_TRACE_TASKS=1"
        TIMEOUT 30)
    add_test(NAME tilefinch-cooperate-boundary-tests
        COMMAND tilefinch-browser-engine-tests --cooperate-boundary-only)
    set_tests_properties(tilefinch-cooperate-boundary-tests PROPERTIES
        LABELS "tilefinch;unit;architecture;input" TIMEOUT 60)
    # Incremental commit frees the candidate session before rebinding the
    # live runtime. Keep this small ownership journey in the sanitizer lane:
    # set_layout must not snapshot the candidate's freed inline stylesheet.
    add_test(NAME tilefinch-candidate-runtime-relocation-tests
        COMMAND tilefinch-browser-engine-tests --pointer-search-only)
    set_tests_properties(tilefinch-candidate-runtime-relocation-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;lifecycle;sanitizer"
        TIMEOUT 30)
    add_test(NAME tilefinch-search-video-journey-tests
        COMMAND tilefinch-browser-engine-tests --search-video-journey-only)
    set_tests_properties(tilefinch-search-video-journey-tests PROPERTIES
        LABELS "tilefinch;journey;navigation;media"
        TIMEOUT 30)
    # Every registered computed-style property, read from a fixture page that
    # authors most of them, against a checked-in dump: a changed resolved
    # value is a reviewable diff. Regenerate with --computed-style-dump.
    add_test(NAME tilefinch-computed-style-golden-tests
        COMMAND tilefinch-browser-engine-tests --computed-style-golden
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/computed-style-dump.html
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/computed-style-dump.golden.txt
            ${CMAKE_CURRENT_BINARY_DIR}/computed-style-dump.actual.txt)
    set_tests_properties(tilefinch-computed-style-golden-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;style"
        TIMEOUT 60)

    # A failed load's typed reason and the failure page's headline for it.
    tilefinch_add_test_binary(tilefinch-navigation-failure-code-tests
        tests/test_navigation_failure_codes.c)
    target_link_libraries(tilefinch-navigation-failure-code-tests PRIVATE
        tilefinch_core tilefinch_psp_ui)
    target_compile_definitions(tilefinch-navigation-failure-code-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-navigation-failure-code-tests
        COMMAND tilefinch-navigation-failure-code-tests)
    set_tests_properties(tilefinch-navigation-failure-code-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;ui" TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-navigation-loading-phase-tests
        tests/test_navigation_loading_phase.c)
    target_link_libraries(tilefinch-navigation-loading-phase-tests PRIVATE
        tilefinch_core)
    target_compile_definitions(tilefinch-navigation-loading-phase-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-navigation-loading-phase-tests
        COMMAND tilefinch-navigation-loading-phase-tests)
    set_tests_properties(tilefinch-navigation-loading-phase-tests PROPERTIES
        LABELS "tilefinch;unit;navigation" TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-script-memory-offer-tests
        tests/test_script_memory_offer.c)
    target_link_libraries(tilefinch-script-memory-offer-tests PRIVATE
        tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-script-memory-offer-tests
        COMMAND tilefinch-script-memory-offer-tests)
    set_tests_properties(tilefinch-script-memory-offer-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;ui;storage" TIMEOUT 60)
    tilefinch_add_test_binary(tilefinch-declarative-refresh-tests
        tests/test_declarative_refresh.c)
    target_link_libraries(tilefinch-declarative-refresh-tests PRIVATE
        tilefinch_core)
    target_compile_definitions(tilefinch-declarative-refresh-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-declarative-refresh-tests
        COMMAND tilefinch-declarative-refresh-tests)
    set_tests_properties(tilefinch-declarative-refresh-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;security;psp"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-page-dialog-tests
        tests/test_page_dialogs.c)
    target_link_libraries(tilefinch-page-dialog-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-page-dialog-tests
        COMMAND tilefinch-page-dialog-tests
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(tilefinch-page-dialog-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-media-capture-tests
        tests/test_media_capture.c)
    target_link_libraries(tilefinch-media-capture-tests PRIVATE
        tilefinch_core)
    add_test(NAME tilefinch-media-capture-tests
        COMMAND tilefinch-media-capture-tests
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(tilefinch-media-capture-tests PROPERTIES
        LABELS "tilefinch;unit;security;web-platform;audio"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-browser-profile-tests
        tests/test_browser_profile.c)
    target_link_libraries(tilefinch-browser-profile-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-browser-profile-tests
        COMMAND tilefinch-browser-profile-tests)
    set_tests_properties(tilefinch-browser-profile-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-img-relayout-tests tests/test_img_relayout.c)
    target_link_libraries(tilefinch-img-relayout-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-img-relayout-tests COMMAND tilefinch-img-relayout-tests)
    tilefinch_add_test_binary(tilefinch-author-css-tests tests/test_author_css.c)
    target_link_libraries(tilefinch-author-css-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-author-css-tests COMMAND tilefinch-author-css-tests)
    tilefinch_add_test_binary(tilefinch-page-press-preview-tests tests/test_page_press_preview.c)
    target_link_libraries(tilefinch-page-press-preview-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-page-press-preview-tests COMMAND tilefinch-page-press-preview-tests)
    tilefinch_add_test_binary(tilefinch-page-zoom-tests tests/test_page_zoom.c)
    target_link_libraries(tilefinch-page-zoom-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-page-zoom-tests COMMAND tilefinch-page-zoom-tests)
    set_tests_properties(tilefinch-page-zoom-tests PROPERTIES
        LABELS "tilefinch;unit;layout;navigation;psp"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-page-find-tests tests/test_page_find.c)
    target_link_libraries(tilefinch-page-find-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-page-find-tests COMMAND tilefinch-page-find-tests)
    set_tests_properties(tilefinch-page-find-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;layout;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-content-blocker-tests
        tests/test_content_blocker.c)
    target_link_libraries(tilefinch-content-blocker-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-content-blocker-tests
        COMMAND tilefinch-content-blocker-tests)
    set_tests_properties(tilefinch-content-blocker-tests PROPERTIES
        LABELS "tilefinch;unit;network;security;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-content-blocker-page-tests
        tests/test_content_blocker_pages.c)
    target_link_libraries(tilefinch-content-blocker-page-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-content-blocker-page-tests
        COMMAND tilefinch-content-blocker-page-tests)
    set_tests_properties(tilefinch-content-blocker-page-tests PROPERTIES
        LABELS "tilefinch;unit;network;web-platform"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-browser-tabs-tests
        tests/test_browser_tabs.c)
    target_link_libraries(tilefinch-browser-tabs-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-browser-tabs-tests
        COMMAND tilefinch-browser-tabs-tests)
    set_tests_properties(tilefinch-browser-tabs-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-offline-library-tests
        tests/test_offline_library.c src/psp_offline_store.c)
    target_link_libraries(tilefinch-offline-library-tests PRIVATE tilefinch_core tilefinch_device_view)
    target_compile_definitions(tilefinch-offline-library-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-offline-library-tests
        COMMAND tilefinch-offline-library-tests)
    set_tests_properties(tilefinch-offline-library-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-offline-download-resolve-tests
        tests/test_offline_download_resolve.c)
    target_link_libraries(tilefinch-offline-download-resolve-tests
        PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-offline-download-resolve-tests
        PRIVATE TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-offline-download-resolve-tests
        COMMAND tilefinch-offline-download-resolve-tests)
    set_tests_properties(tilefinch-offline-download-resolve-tests PROPERTIES
        LABELS "tilefinch;unit;storage;media;psp"
        TIMEOUT 20)

    tilefinch_add_test_binary(tilefinch-popunder-guard-tests
        tests/test_popunder_guard.c)
    target_link_libraries(tilefinch-popunder-guard-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-popunder-guard-tests
        COMMAND tilefinch-popunder-guard-tests)
    set_tests_properties(tilefinch-popunder-guard-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;security" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-input-events-tests
        tests/test_input_events.c)
    target_link_libraries(tilefinch-input-events-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-input-events-tests
        COMMAND tilefinch-input-events-tests)
    set_tests_properties(tilefinch-input-events-tests PROPERTIES
        LABELS "tilefinch;unit;script;controls" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-file-download-tests
        tests/test_file_download.c src/psp_offline_store.c)
    target_link_libraries(tilefinch-file-download-tests PRIVATE tilefinch_psp_ui tilefinch_device_view)
    add_test(NAME tilefinch-file-download-tests COMMAND tilefinch-file-download-tests)
    set_tests_properties(tilefinch-file-download-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-zip-install-tests
        tests/test_zip_install.c src/psp_offline_store.c)
    target_link_libraries(tilefinch-zip-install-tests PRIVATE tilefinch_psp_ui tilefinch_device_view)
    add_test(NAME tilefinch-zip-install-tests COMMAND tilefinch-zip-install-tests)
    if(UNIX AND Python3_EXECUTABLE)
        add_test(NAME tilefinch-storage-restart-journey
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_storage_restart_journey.py"
            $<TARGET_FILE:tilefinch-file-download-tests> $<TARGET_FILE:tilefinch-zip-install-tests>
            $<TARGET_FILE:tilefinch-session-persistence-tests> $<TARGET_FILE:tilefinch-psp-boot-config-tests>)
    endif()
    set_tests_properties(tilefinch-zip-install-tests PROPERTIES
        LABELS "tilefinch;unit;storage;security;psp" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-offline-app-limits-tests
        tests/test_offline_app_limits.c)
    target_link_libraries(tilefinch-offline-app-limits-tests
        PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-offline-app-limits-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-offline-app-limits-tests
        COMMAND tilefinch-offline-app-limits-tests)
    set_tests_properties(tilefinch-offline-app-limits-tests PROPERTIES
        LABELS "tilefinch;unit;storage;psp"
        TIMEOUT 120)

    tilefinch_add_test_binary(tilefinch-offline-app-launch-tests
        tests/test_offline_app_launch.c src/psp_offline_store.c)
    target_link_libraries(tilefinch-offline-app-launch-tests
        PRIVATE tilefinch_psp_ui tilefinch_device_view)
    target_compile_definitions(tilefinch-offline-app-launch-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-offline-app-launch-tests
        COMMAND tilefinch-offline-app-launch-tests)
    set_tests_properties(tilefinch-offline-app-launch-tests PROPERTIES
        LABELS "tilefinch;unit;storage;javascript;game;psp"
        TIMEOUT 120)

    tilefinch_add_test_binary(tilefinch-canvas-overlay-paint-tests
        tests/test_canvas_overlay_paint.c)
    target_link_libraries(tilefinch-canvas-overlay-paint-tests
        PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-canvas-overlay-paint-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-canvas-overlay-paint-tests
        COMMAND tilefinch-canvas-overlay-paint-tests)
    set_tests_properties(tilefinch-canvas-overlay-paint-tests PROPERTIES
        LABELS "tilefinch;unit;render;javascript;psp"
        TIMEOUT 120)

    tilefinch_add_test_binary(tilefinch-screenshot-png-tests
        tests/test_screenshot_png.c src/screenshot_png.c)
    target_include_directories(tilefinch-screenshot-png-tests PRIVATE include internal/include)
    add_test(NAME tilefinch-screenshot-png-tests
        COMMAND tilefinch-screenshot-png-tests)
    set_tests_properties(tilefinch-screenshot-png-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui;storage"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-danzeff-input-tests
        tests/test_danzeff_input.c src/danzeff_input.c)
    target_include_directories(tilefinch-danzeff-input-tests PRIVATE include internal/include)
    add_test(NAME tilefinch-danzeff-input-tests
        COMMAND tilefinch-danzeff-input-tests)
    set_tests_properties(tilefinch-danzeff-input-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui;input"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-omnibox-tests tests/test_omnibox.c)
    target_link_libraries(tilefinch-omnibox-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-omnibox-tests COMMAND tilefinch-omnibox-tests)
    set_tests_properties(tilefinch-omnibox-tests PROPERTIES
        LABELS "tilefinch;unit;navigation;psp"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-stt-component-loader-tests
        tests/test_stt_component_loader.c src/stt/stt_component_loader.c)
    target_include_directories(tilefinch-stt-component-loader-tests PRIVATE
        tests/stt_psp_stubs src/stt)
    target_link_libraries(tilefinch-stt-component-loader-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-stt-component-loader-tests
        COMMAND tilefinch-stt-component-loader-tests)
    set_tests_properties(tilefinch-stt-component-loader-tests PROPERTIES
        LABELS "tilefinch;unit;voice" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-game-audio-mix-tests
        tests/test_game_audio_mix.c)
    target_link_libraries(tilefinch-game-audio-mix-tests PRIVATE tilefinch_core Threads::Threads)
    # Host replay/renderer for recorded game-audio command logs (music
    # previews and tilefinch-treadline-music-render-tests).
    tilefinch_add_test_binary(tilefinch-game-audio-render tests/game_audio_render.c)
    target_link_libraries(tilefinch-game-audio-render PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-mix-tests COMMAND tilefinch-game-audio-mix-tests)
    set_tests_properties(tilefinch-game-audio-mix-tests PROPERTIES
        LABELS "tilefinch;unit;audio;performance" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-game-audio-timeline-tests
        tests/test_game_audio_timeline.c)
    target_link_libraries(tilefinch-game-audio-timeline-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-timeline-tests
        COMMAND tilefinch-game-audio-timeline-tests)
    set_tests_properties(tilefinch-game-audio-timeline-tests PROPERTIES
        LABELS "tilefinch;unit;audio" TIMEOUT 30)
    tilefinch_add_test_binary(tilefinch-game-audio-program-tests
        tests/test_game_audio_program.c)
    target_link_libraries(tilefinch-game-audio-program-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-program-tests
        COMMAND tilefinch-game-audio-program-tests)
    set_tests_properties(tilefinch-game-audio-program-tests PROPERTIES
        LABELS "tilefinch;unit;audio" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-validation-phase-tests
        tests/test_validation_phase.c)
    target_include_directories(tilefinch-validation-phase-tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/internal/include")
    add_test(NAME tilefinch-validation-phase-tests COMMAND tilefinch-validation-phase-tests)
    set_tests_properties(tilefinch-validation-phase-tests PROPERTIES
        LABELS "tilefinch;unit;performance" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-voice-frontend-tests
        tests/test_voice_frontend.c)
    target_link_libraries(
        tilefinch-voice-frontend-tests PRIVATE tilefinch_voice_frontend)
    add_test(NAME tilefinch-voice-frontend-tests
        COMMAND tilefinch-voice-frontend-tests)
    set_tests_properties(tilefinch-voice-frontend-tests PROPERTIES
        LABELS "tilefinch;unit;psp;audio"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-basic-fallback-tests
        tests/test_psp_basic_fallback.c)
    target_link_libraries(tilefinch-psp-basic-fallback-tests
        PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-basic-fallback-tests
        COMMAND tilefinch-psp-basic-fallback-tests)
    set_tests_properties(tilefinch-psp-basic-fallback-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-youtube-login-consent-tests
        tests/test_psp_youtube_login_consent.c)
    target_link_libraries(tilefinch-psp-youtube-login-consent-tests
        PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-youtube-login-consent-tests
        COMMAND tilefinch-psp-youtube-login-consent-tests)
    set_tests_properties(tilefinch-psp-youtube-login-consent-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-local-route-tests
        tests/test_psp_local_route.c)
    target_link_libraries(tilefinch-psp-local-route-tests
        PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-local-route-tests
        COMMAND tilefinch-psp-local-route-tests)
    set_tests_properties(tilefinch-psp-local-route-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-reader-policy-tests
        tests/test_psp_reader_policy.c)
    target_link_libraries(tilefinch-psp-reader-policy-tests
        PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-reader-policy-tests
        COMMAND tilefinch-psp-reader-policy-tests)
    set_tests_properties(tilefinch-psp-reader-policy-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-modal-tests tests/test_psp_modal.c)
    target_link_libraries(tilefinch-psp-modal-tests PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-modal-tests COMMAND tilefinch-psp-modal-tests)
    set_tests_properties(tilefinch-psp-modal-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-image-view-tests tests/test_image_view.c
        src/screenshot_png.c)
    target_link_libraries(tilefinch-image-view-tests PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-image-view-tests COMMAND tilefinch-image-view-tests)
    set_tests_properties(tilefinch-image-view-tests PROPERTIES
        LABELS "tilefinch;unit;image;psp" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-ui-tests tests/test_psp_ui.c)
    target_link_libraries(tilefinch-psp-ui-tests PRIVATE tilefinch_psp_ui)
    # TILEFINCH_TEST_SANS_FONT is the full upstream DejaVuSans.ttf. The two
    # PSP_ paths are the faces actually staged beside the browser EBOOT, and
    # the chrome glyph-coverage test must use those: a covering test that read
    # the full face once certified U+25BA, which no device has ever carried.
    target_compile_definitions(tilefinch-psp-ui-tests PRIVATE
        TILEFINCH_TEST_SANS_FONT="${PSP_BROWSER_SANS_FONT}"
        TILEFINCH_TEST_PSP_SANS_FONT="${PSP_BROWSER_PSP_SANS_FONT}"
        TILEFINCH_TEST_PSP_SANS_BOLD_FONT="${PSP_BROWSER_SANS_BOLD_FONT}")
    add_test(NAME tilefinch-psp-ui-tests COMMAND tilefinch-psp-ui-tests)
    set_tests_properties(tilefinch-psp-ui-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-media-presentation-tests
        tests/test_psp_media_presentation.c)
    target_link_libraries(tilefinch-psp-media-presentation-tests PRIVATE
        tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-media-presentation-tests
        COMMAND tilefinch-psp-media-presentation-tests)
    set_tests_properties(tilefinch-psp-media-presentation-tests PROPERTIES
        LABELS "tilefinch;unit;psp;media;ui;state"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-diagnostic-qr-tests
        tests/test_diagnostic_qr.c)
    target_link_libraries(tilefinch-diagnostic-qr-tests PRIVATE
        tilefinch_diagnostic_qr)
    add_test(NAME tilefinch-diagnostic-qr-tests
        COMMAND tilefinch-diagnostic-qr-tests)
    set_tests_properties(tilefinch-diagnostic-qr-tests PROPERTIES
        LABELS "tilefinch;unit;psp;diagnostics"
        TIMEOUT 10)
    if(NOT PSP)
        add_test(NAME tilefinch-diagnostic-qr-decoder-tests
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_diagnostic_qr_decoder.py")
        set_tests_properties(tilefinch-diagnostic-qr-decoder-tests PROPERTIES
            LABELS "tilefinch;unit;psp;diagnostics"
            TIMEOUT 10)
    endif()

    tilefinch_add_test_binary(tilefinch-bootstrap-footprint-tests
        tests/test_bootstrap_footprint.c)
    target_link_libraries(tilefinch-bootstrap-footprint-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-bootstrap-footprint-tests
        COMMAND tilefinch-bootstrap-footprint-tests)
    set_tests_properties(tilefinch-bootstrap-footprint-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;budget"
        TIMEOUT 60)

    # The generated bootstrap compiled outside tilefinch_core, as the
    # shipping PSP build compiles it and as every other build does
    # (src/bootstrap/README.md).
    foreach(copy shipping full)
        tilefinch_add_test_binary(tilefinch-bootstrap-${copy}-copy-tests
            tests/test_bootstrap_shipping_copy.c
            src/generated/js_bootstrap.c
            src/generated/js_bootstrap_bytecode.c)
        target_include_directories(tilefinch-bootstrap-${copy}-copy-tests
            PRIVATE $<TARGET_PROPERTY:tilefinch_core,INCLUDE_DIRECTORIES>)
        target_link_libraries(tilefinch-bootstrap-${copy}-copy-tests
            PRIVATE qjs lexbor_static tilefinch_brotli_decode)
        foreach(feature IN LISTS tilefinch_bootstrap_features)
            if(${feature})
                target_compile_definitions(tilefinch-bootstrap-${copy}-copy-tests
                    PRIVATE ${feature}=1)
            endif()
        endforeach()
        if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(tilefinch-bootstrap-${copy}-copy-tests
                PRIVATE -Wno-overlength-strings)
        endif()
        add_test(NAME tilefinch-bootstrap-${copy}-copy-tests
            COMMAND tilefinch-bootstrap-${copy}-copy-tests)
        set_tests_properties(tilefinch-bootstrap-${copy}-copy-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;bootstrap"
            TIMEOUT 30)
    endforeach()
    target_compile_definitions(tilefinch-bootstrap-shipping-copy-tests
        PRIVATE TILEFINCH_BOOTSTRAP_SHIPPING_COPY=1)

    # A PSP build cannot pick the shipping copy by hand.
    add_test(NAME tilefinch-bootstrap-copy-guard-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bootstrap_copy_guard.py
            ${CMAKE_C_COMPILER}
            "$<JOIN:$<TARGET_PROPERTY:tilefinch_core,INCLUDE_DIRECTORIES>;$<TARGET_PROPERTY:qjs,INTERFACE_INCLUDE_DIRECTORIES>;$<TARGET_PROPERTY:lexbor_static,INTERFACE_INCLUDE_DIRECTORIES>,|>")
    set_tests_properties(tilefinch-bootstrap-copy-guard-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;bootstrap"
        TIMEOUT 60)

    # A realm booted from the shipping copy runs a page that uses every
    # module with a test-probe region.
    tilefinch_add_test_binary(tilefinch-bootstrap-shipping-realm-tests
        tests/test_bootstrap_shipping_realm.c)
    target_link_libraries(tilefinch-bootstrap-shipping-realm-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-bootstrap-shipping-realm-tests
        COMMAND tilefinch-bootstrap-shipping-realm-tests)
    set_tests_properties(tilefinch-bootstrap-shipping-realm-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;bootstrap"
        ENVIRONMENT "TILEFINCH_TEST_SCRATCH_DIR=${CMAKE_BINARY_DIR}/test-scratch"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-blob-memory-budget-tests
        tests/test_blob_memory_budget.c)
    target_link_libraries(tilefinch-blob-memory-budget-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-blob-memory-budget-tests
        COMMAND tilefinch-blob-memory-budget-tests)
    set_tests_properties(tilefinch-blob-memory-budget-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;budget"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-psp-boot-config-tests
        tests/test_psp_boot_config.c)
    target_link_libraries(tilefinch-psp-boot-config-tests
        PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-boot-config-tests
        COMMAND tilefinch-psp-boot-config-tests)
    set_tests_properties(tilefinch-psp-boot-config-tests PROPERTIES
        LABELS "tilefinch;unit;psp;config"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-boot-handoff-tests
        tests/test_psp_boot_handoff.c)
    target_link_libraries(tilefinch-psp-boot-handoff-tests PRIVATE tilefinch_boot_handoff)
    add_test(NAME tilefinch-psp-boot-handoff-tests COMMAND tilefinch-psp-boot-handoff-tests)
    set_tests_properties(tilefinch-psp-boot-handoff-tests PROPERTIES
        LABELS "tilefinch;unit;psp;lifecycle;update" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-boot-order-tests
        tests/test_psp_boot_order.c)
    target_link_libraries(tilefinch-psp-boot-order-tests
        PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-boot-order-tests
        COMMAND tilefinch-psp-boot-order-tests)
    set_tests_properties(tilefinch-psp-boot-order-tests PROPERTIES
        LABELS "tilefinch;unit;psp;config"
        TIMEOUT 10)

    # Scripted-input harness. The parser and stepper are host-neutral on
    # purpose: this replays the checked-in scenario through the same object
    # the validation EBOOT runs, so a renumbered menu row fails here in a
    # second rather than in an emulator run. Receiver coverage is the device
    # golden's job (scripts/run-ppsspp-input-script.sh).
    tilefinch_add_test_binary(tilefinch-psp-input-script-tests
        tests/test_psp_input_script.c
        src/psp_input_script.c)
    target_link_libraries(tilefinch-psp-input-script-tests
        PRIVATE tilefinch_psp_ui)
    target_compile_definitions(tilefinch-psp-input-script-tests PRIVATE
        TILEFINCH_INPUT_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/input-scripts")
    add_test(NAME tilefinch-psp-input-script-tests
        COMMAND tilefinch-psp-input-script-tests)
    set_tests_properties(tilefinch-psp-input-script-tests PROPERTIES
        LABELS "tilefinch;unit;psp;input"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-tabs-tests tests/test_psp_tabs.c)
    target_link_libraries(tilefinch-psp-tabs-tests PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-tabs-tests COMMAND tilefinch-psp-tabs-tests)
    set_tests_properties(tilefinch-psp-tabs-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state;navigation" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-bookmark-tests tests/test_psp_bookmarks.c)
    target_link_libraries(tilefinch-psp-bookmark-tests PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-bookmark-tests COMMAND tilefinch-psp-bookmark-tests)
    set_tests_properties(tilefinch-psp-bookmark-tests PROPERTIES
        LABELS "tilefinch;unit;psp;profile;ui" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-profile-store-tests
        tests/test_psp_profile_store.c)
    target_link_libraries(tilefinch-psp-profile-store-tests
        PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-profile-store-tests
        COMMAND tilefinch-psp-profile-store-tests)
    set_tests_properties(tilefinch-psp-profile-store-tests PROPERTIES
        LABELS "tilefinch;unit;psp;profile"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-ui-language-repair-tests
        tests/test_psp_ui_language_repair.c)
    target_link_libraries(tilefinch-psp-ui-language-repair-tests
        PRIVATE tilefinch_psp_app_support)
    target_compile_definitions(tilefinch-psp-ui-language-repair-tests PRIVATE
        TILEFINCH_UI_RESOURCE_ROOT="${TILEFINCH_UI_RESOURCE_ROOT}")
    if(NOT PSP)
        add_dependencies(tilefinch-psp-ui-language-repair-tests
            tilefinch-ui-resources)
    endif()
    add_test(NAME tilefinch-psp-ui-language-repair-tests
        COMMAND tilefinch-psp-ui-language-repair-tests)
    set_tests_properties(tilefinch-psp-ui-language-repair-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui;storage"
        TIMEOUT 20)

    tilefinch_add_test_binary(tilefinch-psp-lifecycle-tests
        tests/test_psp_lifecycle.c)
    target_link_libraries(tilefinch-psp-lifecycle-tests
        PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-lifecycle-tests
        COMMAND tilefinch-psp-lifecycle-tests)
    set_tests_properties(tilefinch-psp-lifecycle-tests PROPERTIES
        LABELS "tilefinch;unit;psp;lifecycle"
        TIMEOUT 10)

    # The recorded update route's sidecar (validation-only seam in
    # src/psp_update_e2e.c): refusals that keep it off the user's install.
    tilefinch_add_test_binary(tilefinch-psp-update-route-tests
        tests/test_psp_update_route.c
        src/psp_update_route.c
        src/install_paths.c)
    target_include_directories(tilefinch-psp-update-route-tests
        PRIVATE include internal/include)
    add_test(NAME tilefinch-psp-update-route-tests
        COMMAND tilefinch-psp-update-route-tests)
    set_tests_properties(tilefinch-psp-update-route-tests PROPERTIES
        LABELS "tilefinch;unit;psp;update"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-update-session-tests
        tests/test_psp_update_session.c)
    target_link_libraries(tilefinch-psp-update-session-tests
        PRIVATE tilefinch_psp_app_support)
    add_test(NAME tilefinch-psp-update-session-tests
        COMMAND tilefinch-psp-update-session-tests)
    set_tests_properties(tilefinch-psp-update-session-tests PROPERTIES
        LABELS "tilefinch;unit;psp;update"
        TIMEOUT 10)

    add_library(tilefinch_psp_power_test_ui STATIC
        src/psp_ui.c
        src/psp_ui_draw.c
        src/psp_ui_media.c
        src/psp_ui_surfaces.c
        src/psp_ui_panels.c
        src/psp_image_view.c
        src/psp_ui_theme.c
        src/psp_ui_menu.c
        src/psp_power_policy.c)
    target_include_directories(tilefinch_psp_power_test_ui PUBLIC include internal/include)
    target_link_libraries(
        tilefinch_psp_power_test_ui PUBLIC tilefinch_core)
    target_compile_definitions(tilefinch_psp_power_test_ui PRIVATE
        TILEFINCH_PSP_POWER_TEST_MENU=1)
    tilefinch_add_test_binary(
        tilefinch-psp-power-menu-tests tests/test_psp_power_menu.c)
    target_link_libraries(
        tilefinch-psp-power-menu-tests
        PRIVATE tilefinch_psp_power_test_ui)
    add_test(
        NAME tilefinch-psp-power-menu-tests
        COMMAND tilefinch-psp-power-menu-tests)
    set_tests_properties(
        tilefinch-psp-power-menu-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui;power"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-media-scale-tests
        tests/test_psp_media_scale.c)
    target_link_libraries(tilefinch-psp-media-scale-tests PRIVATE
        tilefinch_psp_media_scale)
    add_test(NAME tilefinch-psp-media-scale-tests
        COMMAND tilefinch-psp-media-scale-tests)
    set_tests_properties(tilefinch-psp-media-scale-tests PROPERTIES
        LABELS "tilefinch;unit;psp;media"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-media-present-tests
        tests/test_psp_media_present.c)
    target_link_libraries(tilefinch-psp-media-present-tests PRIVATE
        tilefinch_psp_media_present)
    add_test(NAME tilefinch-psp-media-present-tests
        COMMAND tilefinch-psp-media-present-tests)
    set_tests_properties(tilefinch-psp-media-present-tests PROPERTIES
        LABELS "tilefinch;unit;psp;media"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-present-chrome-stability-tests
        tests/test_present_chrome_stability.c)
    target_link_libraries(tilefinch-present-chrome-stability-tests PRIVATE
        tilefinch_psp_display
        tilefinch_psp_media_present
        tilefinch_psp_ui)
    add_test(NAME tilefinch-present-chrome-stability-tests
        COMMAND tilefinch-present-chrome-stability-tests)
    set_tests_properties(tilefinch-present-chrome-stability-tests PROPERTIES
        LABELS "tilefinch;unit;psp;media"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-display-tests tests/test_psp_display.c)
    target_link_libraries(tilefinch-psp-display-tests PRIVATE
        tilefinch_psp_display)
    add_test(NAME tilefinch-psp-display-tests
        COMMAND tilefinch-psp-display-tests)
    # Exercise the real panel's channel order with the same fake scanout.
    tilefinch_add_test_binary(tilefinch-psp-display-native-color-tests
        tests/test_psp_display.c src/psp_display.c)
    target_include_directories(tilefinch-psp-display-native-color-tests PRIVATE include internal/include)
    target_compile_definitions(tilefinch-psp-display-native-color-tests PRIVATE
        TILEFINCH_TEST_PSP_PIXEL_ORDER=1)
    add_test(NAME tilefinch-psp-display-native-color-tests
        COMMAND tilefinch-psp-display-native-color-tests)
    set_tests_properties(tilefinch-psp-display-tests tilefinch-psp-display-native-color-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-dynamic-script-async-tests
        tests/test_dynamic_script_async.c)
    target_link_libraries(tilefinch-dynamic-script-async-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-dynamic-script-async-tests
        COMMAND tilefinch-dynamic-script-async-tests)
    set_tests_properties(tilefinch-dynamic-script-async-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;network;async"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-image-decode-scaled-tests
        tests/test_image_decode_scaled.c)
    target_link_libraries(tilefinch-image-decode-scaled-tests PRIVATE
        tilefinch_core)
    target_include_directories(tilefinch-image-decode-scaled-tests PRIVATE
        "${stb_SOURCE_DIR}")
    add_test(NAME tilefinch-image-decode-scaled-tests
        COMMAND tilefinch-image-decode-scaled-tests)
    set_tests_properties(tilefinch-image-decode-scaled-tests PROPERTIES
        LABELS "tilefinch;unit;image;memory"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-json-scan-tests
        tests/test_json_scan.c)
    target_link_libraries(tilefinch-json-scan-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-json-scan-tests
        COMMAND tilefinch-json-scan-tests)
    set_tests_properties(tilefinch-json-scan-tests PROPERTIES
        LABELS "tilefinch;unit;security" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-text-encoding-tests
        tests/test_text_encoding.c)
    target_link_libraries(tilefinch-text-encoding-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-text-encoding-tests
        COMMAND tilefinch-text-encoding-tests)
    set_tests_properties(tilefinch-text-encoding-tests PROPERTIES
        LABELS "tilefinch;unit" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-dom-bridge-call-tests
        tests/test_dom_bridge_calls.c)
    target_link_libraries(tilefinch-dom-bridge-call-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-dom-bridge-call-tests
        COMMAND tilefinch-dom-bridge-call-tests)
    set_tests_properties(tilefinch-dom-bridge-call-tests PROPERTIES
        LABELS "tilefinch;unit;javascript"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-js-responsiveness-tests
        tests/test_js_responsiveness.c)
    target_link_libraries(tilefinch-js-responsiveness-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-js-responsiveness-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    add_test(NAME tilefinch-js-responsiveness-tests
        COMMAND tilefinch-js-responsiveness-tests)
    set_tests_properties(tilefinch-js-responsiveness-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;responsiveness"
        TIMEOUT 30)
    # Script profiling is read once per process, so the refused-context
    # profile check runs in a process of its own.
    add_test(NAME tilefinch-js-runtime-abandon-profile-tests
        COMMAND tilefinch-js-responsiveness-tests --profile-abandon-only)
    set_tests_properties(tilefinch-js-runtime-abandon-profile-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-game-audio-slots-tests
        tests/test_game_audio_slots.c)
    target_link_libraries(tilefinch-game-audio-slots-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-slots-tests
        COMMAND tilefinch-game-audio-slots-tests)
    set_tests_properties(tilefinch-game-audio-slots-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;audio"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-game-audio-slots-fault-tests
        tests/test_game_audio_slots_faults.c)
    target_link_libraries(tilefinch-game-audio-slots-fault-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-slots-fault-tests
        COMMAND tilefinch-game-audio-slots-fault-tests)
    set_tests_properties(tilefinch-game-audio-slots-fault-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;audio"
        TIMEOUT 120)

    tilefinch_add_test_binary(tilefinch-game-audio-selection-tests
        tests/test_game_audio_selection.c)
    target_link_libraries(tilefinch-game-audio-selection-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-game-audio-selection-tests
        COMMAND tilefinch-game-audio-selection-tests)
    set_tests_properties(tilefinch-game-audio-selection-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;audio"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-async-lifecycle-tests tests/test_async_lifecycle.c)
    target_link_libraries(tilefinch-async-lifecycle-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-async-lifecycle-tests COMMAND tilefinch-async-lifecycle-tests)
    set_tests_properties(tilefinch-async-lifecycle-tests PROPERTIES
        LABELS "tilefinch;unit;state;javascript" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-web-conformance-tests
        tests/test_web_conformance.c)
    target_link_libraries(tilefinch-web-conformance-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-web-conformance-tests
        COMMAND tilefinch-web-conformance-tests)
    set_tests_properties(tilefinch-web-conformance-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;conformance"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-web-forms-dom-tests
        tests/test_web_forms_dom.c)
    target_link_libraries(tilefinch-web-forms-dom-tests PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-web-forms-dom-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-web-forms-dom-tests
        COMMAND tilefinch-web-forms-dom-tests)
    set_tests_properties(tilefinch-web-forms-dom-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;conformance"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-web-platform-conformance-tests
        tests/test_web_platform_conformance.c)
    target_link_libraries(tilefinch-web-platform-conformance-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-web-platform-conformance-tests
        COMMAND tilefinch-web-platform-conformance-tests)
    set_tests_properties(tilefinch-web-platform-conformance-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;conformance"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-module-bytecode-tests
        tests/test_module_bytecode.c)
    target_link_libraries(tilefinch-module-bytecode-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-module-bytecode-tests
        COMMAND tilefinch-module-bytecode-tests)
    set_tests_properties(tilefinch-module-bytecode-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-function-source-store-tests
        tests/test_function_source_store.c)
    target_link_libraries(tilefinch-function-source-store-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-function-source-store-tests
        COMMAND tilefinch-function-source-store-tests)
    set_tests_properties(tilefinch-function-source-store-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-classic-bytecode-tests
        tests/test_classic_bytecode.c)
    target_link_libraries(tilefinch-classic-bytecode-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-classic-bytecode-tests
        COMMAND tilefinch-classic-bytecode-tests)
    set_tests_properties(tilefinch-classic-bytecode-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 30)

    # The persistent compiled-script tier, in host directories under the
    # build tree only (the tier refuses device paths on host builds).
    tilefinch_add_test_binary(tilefinch-script-disk-cache-tests
        tests/test_script_disk_cache.c)
    target_link_libraries(tilefinch-script-disk-cache-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-script-disk-cache-tests
        COMMAND tilefinch-script-disk-cache-tests)
    set_tests_properties(tilefinch-script-disk-cache-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;storage"
        ENVIRONMENT "TILEFINCH_TEST_SCRATCH_DIR=${CMAKE_BINARY_DIR}/test-scratch"
        TIMEOUT 60)

    # Lazy webpack bundle records (RAM and the persistent tier, in host
    # directories under the build tree only).
    tilefinch_add_test_binary(tilefinch-lazy-bundle-record-tests
        tests/test_lazy_bundle_records.c)
    target_link_libraries(tilefinch-lazy-bundle-record-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-lazy-bundle-record-tests
        COMMAND tilefinch-lazy-bundle-record-tests)
    set_tests_properties(tilefinch-lazy-bundle-record-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;storage"
        ENVIRONMENT "TILEFINCH_TEST_SCRATCH_DIR=${CMAKE_BINARY_DIR}/test-scratch"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-canvas-webgl-conformance-tests
        tests/test_canvas_webgl_conformance.c src/psp_offline_store.c)
    target_link_libraries(tilefinch-canvas-webgl-conformance-tests
        PRIVATE tilefinch_core tilefinch_device_view)
    target_compile_definitions(tilefinch-canvas-webgl-conformance-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-canvas-webgl-conformance-tests
        COMMAND tilefinch-canvas-webgl-conformance-tests)
    set_tests_properties(tilefinch-canvas-webgl-conformance-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;canvas;webgl;game"
        TIMEOUT 90)
    add_test(NAME tilefinch-treadline-feature-budget-tests
        COMMAND tilefinch-canvas-webgl-conformance-tests --treadline-features)
    set_tests_properties(tilefinch-treadline-feature-budget-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;game;memory"
        TIMEOUT 90)
    # Aim guide: exact cast vs real shells across seeded arenas, cache,
    # concealment, settings, instance admission, tracers, determinism.
    add_test(NAME tilefinch-treadline-aim-guide-tests
        COMMAND tilefinch-canvas-webgl-conformance-tests --treadline-aim-guide)
    set_tests_properties(tilefinch-treadline-aim-guide-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;game"
        TIMEOUT 120)
    add_test(NAME tilefinch-treadline-host-proxy-tests
        COMMAND tilefinch-canvas-webgl-conformance-tests --treadline-host-profile)
    set_tests_properties(tilefinch-treadline-host-proxy-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;game;performance"
        TIMEOUT 30)
    # The loopback lab runner both Treadline gates below share, against a
    # stand-in lab (no build needed); skips (77) without loopback sockets.
    add_test(NAME tilefinch-treadline-lab-runner-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_treadline_lab_runner.py)
    set_tests_properties(tilefinch-treadline-lab-runner-tests PROPERTIES
        LABELS "tilefinch;unit;game;tooling"
        SKIP_RETURN_CODE 77
        TIMEOUT 30)
    # Real 480x272 layout of every Treadline menu screen in the lab: no
    # clipped labels, no panel scrolling, focus visible. Serves over
    # loopback and skips (77) where loopback sockets are forbidden.
    add_test(NAME tilefinch-treadline-menu-layout-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-treadline-menu-layout.py
            --lab $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-treadline-menu-layout-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;game;layout"
        SKIP_RETURN_CODE 77
        TIMEOUT 120)
    # Approved reference screenshots of Treadline's key scenes (title,
    # menus, Controls pages, Practice Range, pause, HUD in play, each
    # authored arena's opening view), pixel for pixel in the lab. A failure
    # writes the render and a diff image to treadline-references/ and names
    # the approve command (--update-references) for intended changes.
    add_test(NAME tilefinch-treadline-reference-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-treadline-references.py
            --lab $<TARGET_FILE:psp-browser-interactive-lab>
            --out ${CMAKE_CURRENT_BINARY_DIR}/treadline-references)
    set_tests_properties(tilefinch-treadline-reference-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;game;visual"
        SKIP_RETURN_CODE 77
        TIMEOUT 180)
    # The milestone PPSSPP visual review (scripts/visual-review.py) needs the
    # emulator and a validation PSP build, so it is a build target, never a
    # test: cmake --build build-preset-release --target treadline-visual-review
    if(TARGET tilefinch-video-blink AND TARGET tilefinch-offline-library-fixture)
    set(TILEFINCH_VISUAL_REVIEW_PSP_BUILD
        "${CMAKE_CURRENT_SOURCE_DIR}/build-preset-psp-validation" CACHE PATH
        "Validation PSP build (EBOOT.PBP) recorded by the treadline-visual-review target")
    add_custom_target(treadline-visual-review
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/visual-review.py
            --build-dir ${TILEFINCH_VISUAL_REVIEW_PSP_BUILD}
            --tools ${CMAKE_CURRENT_BINARY_DIR}
            --lab $<TARGET_FILE:psp-browser-interactive-lab>
            --out ${CMAKE_CURRENT_BINARY_DIR}/treadline-visual-review
        DEPENDS tilefinch-offline-library-fixture tilefinch-video-motion
            tilefinch-video-blink psp-browser-interactive-lab
        USES_TERMINAL
        COMMENT "Recording Treadline's standard scenarios in PPSSPP (about 10 minutes)")
    endif()

    tilefinch_add_output_test(tilefinch-usability-probe-read-only
        COMMAND psp-browser-interactive-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/usability-probe-inert.html
            --fetch-scripts --ticks 2 --probe-usability --no-loop-capture
        EXPECT "usability-probe focus=ready.*activation=not-run.*handlers=0/0 network=0/0"
        REJECT "CLICKED_BY_PROBE;activations=[1-9]"
        TIMEOUT 10)
    set_tests_properties(tilefinch-usability-probe-read-only PROPERTIES
        LABELS "tilefinch;unit;acceptance;tooling;javascript")

    tilefinch_add_output_test(tilefinch-blank-reader-recurring-recovery
        COMMAND psp-browser-interactive-lab
            --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/reader-recovery-recurring.html
            --fetch-scripts --ticks 16 --tick-ms 20 --pace-real-time
            --no-loop-capture
        EXPECT "(basic|reader)-recovery available=yes.*applied=yes activated=yes"
        TIMEOUT 10)
    set_tests_properties(tilefinch-blank-reader-recurring-recovery PROPERTIES
        LABELS "tilefinch;unit;acceptance;tooling;javascript;reader;lifecycle")

    add_test(NAME tilefinch-actionable-page-qualification
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/run-actionable-page-qualification.sh
            ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}/actionable-page-qualification)
    set_tests_properties(tilefinch-actionable-page-qualification PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        LABELS "tilefinch;unit;acceptance;navigation;javascript;usability"
        TIMEOUT 15)

    if(PSP_BROWSER_JS_PROPERTY_FAULT_TRACE)
        tilefinch_add_output_test(tilefinch-property-miss-trace-tests
            COMMAND psp-browser-interactive-lab
                --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/property_miss_trace.html
                --no-external-resources
                --ticks 1
                --no-loop-capture
            EXPECT "quickjs-property-miss.*base=object.*property=\\\"optionalStandardFeature\\\""
            TIMEOUT 10)
        set_tests_properties(tilefinch-property-miss-trace-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_JS_PROPERTY_FAULTS=16"
            LABELS "tilefinch;unit;javascript;diagnostic")

        tilefinch_add_output_test(tilefinch-property-absent-trace-tests
            COMMAND psp-browser-interactive-lab
                --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/property_miss_trace.html
                --no-external-resources
                --ticks 1
                --no-loop-capture
            EXPECT "quickjs-property-absent.*base=object.*property=\\\"<string:12:missingViaIn>\\\""
            TIMEOUT 10)
        set_tests_properties(tilefinch-property-absent-trace-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_JS_PROPERTY_FAULTS=absent"
            LABELS "tilefinch;unit;javascript;diagnostic")

        tilefinch_add_output_test(tilefinch-property-fault-trace-tests
            COMMAND psp-browser-interactive-lab
                --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/property_fault_trace.html
                --no-external-resources
                --ticks 1
                --no-loop-capture
            EXPECT "quickjs-property-fault.*base=undefined.*property=\\\"<string:12:computed-key>\\\""
            TIMEOUT 10)
        set_tests_properties(tilefinch-property-fault-trace-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_JS_PROPERTY_FAULTS=16"
            LABELS "tilefinch;unit;javascript;diagnostic")

        tilefinch_add_output_test(tilefinch-property-fault-only-trace-tests
            COMMAND psp-browser-interactive-lab
                --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/property_fault_trace.html
                --no-external-resources
                --ticks 1
                --no-loop-capture
            EXPECT "quickjs-property-fault.*base=undefined.*property=\\\"<string:12:computed-key>\\\""
            REJECT "quickjs-property-miss"
            TIMEOUT 10)
        set_tests_properties(tilefinch-property-fault-only-trace-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_JS_PROPERTY_FAULTS=fault"
            LABELS "tilefinch;unit;javascript;diagnostic")

        tilefinch_add_output_test(tilefinch-property-write-fault-trace-tests
            COMMAND psp-browser-interactive-lab
                --fixture
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/property_fault_trace.html
                --no-external-resources
                --ticks 1
                --no-loop-capture
            EXPECT "quickjs-property-fault.*base=undefined.*property=\\\"<string:12:write-target>\\\""
            TIMEOUT 10)
        set_tests_properties(tilefinch-property-write-fault-trace-tests PROPERTIES
            ENVIRONMENT "TILEFINCH_TRACE_JS_PROPERTY_FAULTS=16"
            LABELS "tilefinch;unit;javascript;diagnostic")
    endif()

    tilefinch_add_test_binary(tilefinch-script-admission-tests
        tests/test_script_admission.c)
    target_link_libraries(tilefinch-script-admission-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-script-admission-tests
        COMMAND tilefinch-script-admission-tests)
    set_tests_properties(tilefinch-script-admission-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-script-lazy-tests tests/test_script_lazy.c)
    target_link_libraries(tilefinch-script-lazy-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-script-lazy-tests COMMAND tilefinch-script-lazy-tests)
    set_tests_properties(tilefinch-script-lazy-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 30)

    if(Python3_Interpreter_FOUND AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU"
       AND EXISTS "${tilefinch_freetype_source}/src/truetype/ttgxvar.c")
        add_test(NAME tilefinch-freetype-variation-frame-tests
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_freetype_variation_frame.py"
                --source "${tilefinch_freetype_source}/src/truetype/ttgxvar.c"
                --compiler "${CMAKE_C_COMPILER}")
        set_tests_properties(tilefinch-freetype-variation-frame-tests PROPERTIES
            LABELS "tilefinch;unit;font;sanitizer" TIMEOUT 30)
    endif()

    tilefinch_add_test_binary(tilefinch-quickjs-array-buffer-owner-tests
        tests/test_quickjs_array_buffer_owner.c)
    target_link_libraries(tilefinch-quickjs-array-buffer-owner-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-array-buffer-owner-tests
        COMMAND tilefinch-quickjs-array-buffer-owner-tests)
    set_tests_properties(tilefinch-quickjs-array-buffer-owner-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-quickjs-unused-locals-tests
        tests/test_quickjs_unused_locals.c)
    target_link_libraries(tilefinch-quickjs-unused-locals-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-unused-locals-tests
        COMMAND tilefinch-quickjs-unused-locals-tests)
    set_tests_properties(tilefinch-quickjs-unused-locals-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory;sanitizer" TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-quickjs-atomics-tests
        tests/test_quickjs_atomics.c)
    target_link_libraries(tilefinch-quickjs-atomics-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-atomics-tests
        COMMAND tilefinch-quickjs-atomics-tests)
    set_tests_properties(tilefinch-quickjs-atomics-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;sanitizer" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-quickjs-read-refusal-tests
        tests/test_quickjs_read_refusal.c)
    target_link_libraries(tilefinch-quickjs-read-refusal-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-read-refusal-tests
        COMMAND tilefinch-quickjs-read-refusal-tests)
    set_tests_properties(tilefinch-quickjs-read-refusal-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer"
        TIMEOUT 40)

    tilefinch_add_test_binary(tilefinch-quickjs-compact-map-tests
        tests/test_quickjs_compact_map.c)
    target_link_libraries(tilefinch-quickjs-compact-map-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-compact-map-tests
        COMMAND tilefinch-quickjs-compact-map-tests)
    set_tests_properties(tilefinch-quickjs-compact-map-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-quickjs-pinned-atoms-tests
        tests/test_quickjs_pinned_atoms.c)
    target_link_libraries(tilefinch-quickjs-pinned-atoms-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-pinned-atoms-tests
        COMMAND tilefinch-quickjs-pinned-atoms-tests)
    set_tests_properties(tilefinch-quickjs-pinned-atoms-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-quickjs-interface-snapshot-tests
        tests/test_quickjs_interface_snapshot.c)
    target_link_libraries(tilefinch-quickjs-interface-snapshot-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-interface-snapshot-tests
        COMMAND tilefinch-quickjs-interface-snapshot-tests)
    set_tests_properties(tilefinch-quickjs-interface-snapshot-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-quickjs-oom-tests
        tests/test_quickjs_oom.c)
    target_link_libraries(tilefinch-quickjs-oom-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-oom-tests
        COMMAND tilefinch-quickjs-oom-tests)
    set_tests_properties(tilefinch-quickjs-oom-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-quickjs-property-creation-tests
        tests/test_quickjs_property_creation.c)
    target_link_libraries(tilefinch-quickjs-property-creation-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-property-creation-tests
        COMMAND tilefinch-quickjs-property-creation-tests)
    set_tests_properties(tilefinch-quickjs-property-creation-tests
        PROPERTIES
        LABELS "tilefinch;unit;javascript;memory;sanitizer"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-quickjs-json-parse-tests
        tests/test_quickjs_json_parse.c)
    target_link_libraries(tilefinch-quickjs-json-parse-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-json-parse-tests
        COMMAND tilefinch-quickjs-json-parse-tests)
    set_tests_properties(tilefinch-quickjs-json-parse-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;allocator;sanitizer"
        TIMEOUT 120)

    # Error.stack and error positions from the compact line tables, against
    # a golden file written with upstream's encoding.
    tilefinch_add_test_binary(tilefinch-quickjs-line-table-tests
        tests/test_quickjs_line_tables.c)
    target_link_libraries(tilefinch-quickjs-line-table-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-line-table-tests
        COMMAND tilefinch-quickjs-line-table-tests
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/quickjs-line-table-positions.golden.txt)
    set_tests_properties(tilefinch-quickjs-line-table-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;sanitizer"
        TIMEOUT 60)

    # Class-field initializer positions: unchanged stacks, and a compile
    # time that does not grow with the class's offset in the file.
    tilefinch_add_test_binary(tilefinch-quickjs-class-field-position-tests
        tests/test_quickjs_class_field_positions.c)
    target_link_libraries(tilefinch-quickjs-class-field-position-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-class-field-position-tests
        COMMAND tilefinch-quickjs-class-field-position-tests)
    set_tests_properties(tilefinch-quickjs-class-field-position-tests PROPERTIES
        LABELS "tilefinch;unit;javascript"
        TIMEOUT 120)

    tilefinch_add_test_binary(tilefinch-quickjs-native-call-tests
        tests/test_quickjs_native_calls.c)
    target_link_libraries(tilefinch-quickjs-native-call-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-native-call-tests
        COMMAND tilefinch-quickjs-native-call-tests)
    set_tests_properties(tilefinch-quickjs-native-call-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;sanitizer"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-quickjs-lazy-function-tests
        tests/test_quickjs_lazy_functions.c)
    target_link_libraries(tilefinch-quickjs-lazy-function-tests
        PRIVATE tilefinch_core)
    tilefinch_add_test_binary(tilefinch-quickjs-external-source-tests
        tests/test_quickjs_external_source.c)
    target_link_libraries(tilefinch-quickjs-external-source-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-quickjs-external-source-tests
        COMMAND tilefinch-quickjs-external-source-tests)
    set_tests_properties(tilefinch-quickjs-external-source-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory"
        TIMEOUT 60)
    # One iteration per kernel: proves every kernel compiles and runs
    # on this engine build, so a PSP bench run cannot fail on a kernel
    # the host never exercised.
    add_test(NAME tilefinch-js-bench-smoke-tests
        COMMAND tilefinch-js-bench --scale 0 --repeat 1)
    set_tests_properties(tilefinch-js-bench-smoke-tests PROPERTIES
        LABELS "tilefinch;unit;javascript" TIMEOUT 60)
    add_test(NAME tilefinch-js-bench-selection-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_js_bench_selection.py
            $<TARGET_FILE:tilefinch-js-bench>)
    set_tests_properties(tilefinch-js-bench-selection-tests PROPERTIES
        LABELS "tilefinch;unit;javascript" TIMEOUT 30)
    add_test(NAME tilefinch-quickjs-lazy-function-tests
        COMMAND tilefinch-quickjs-lazy-function-tests)
    set_tests_properties(tilefinch-quickjs-lazy-function-tests PROPERTIES
        LABELS "tilefinch;unit;javascript;memory;sanitizer"
        TIMEOUT 60)

    tilefinch_add_test_binary(tilefinch-stylesheet-resource-tests
        tests/test_stylesheet_resources.c)
    target_link_libraries(tilefinch-stylesheet-resource-tests
        PRIVATE tilefinch_core)
    target_compile_definitions(tilefinch-stylesheet-resource-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tilefinch-stylesheet-resource-tests
        COMMAND tilefinch-stylesheet-resource-tests)
    set_tests_properties(tilefinch-stylesheet-resource-tests PROPERTIES
        LABELS "tilefinch;unit;network;style"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-web-font-tests tests/test_web_fonts.c)
    target_link_libraries(tilefinch-web-font-tests PRIVATE tilefinch_core)
    if(TARGET tilefinch_brotli_test_encode)
        target_link_libraries(tilefinch-web-font-tests PRIVATE tilefinch_brotli_test_encode)
        target_compile_definitions(tilefinch-web-font-tests PRIVATE TILEFINCH_TEST_WOFF2=1)
    endif()
    target_compile_definitions(tilefinch-web-font-tests PRIVATE
        TILEFINCH_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(PSP_BROWSER_FREETYPE_AVAILABLE)
        target_compile_definitions(tilefinch-web-font-tests PRIVATE
            TILEFINCH_TEST_HAVE_FREETYPE=1)
    endif()
    add_test(NAME tilefinch-web-font-tests COMMAND tilefinch-web-font-tests)
    set_tests_properties(tilefinch-web-font-tests PROPERTIES
        LABELS "tilefinch;unit;network;style;font;security"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-budget-concurrent-tests
        tests/test_budget_concurrent.c)
    target_link_libraries(tilefinch-budget-concurrent-tests
        PRIVATE tilefinch_core Threads::Threads)
    add_test(NAME tilefinch-budget-concurrent-tests
        COMMAND tilefinch-budget-concurrent-tests)
    set_tests_properties(tilefinch-budget-concurrent-tests PROPERTIES
        LABELS "tilefinch;unit;allocator;concurrency;sanitizer"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-fetch-background-ownership-tests
        tests/test_fetch_background_ownership.c)
    target_include_directories(tilefinch-fetch-background-ownership-tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
                ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/internal/include)
    target_link_libraries(tilefinch-fetch-background-ownership-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-fetch-background-ownership-tests
        COMMAND tilefinch-fetch-background-ownership-tests)
    set_tests_properties(tilefinch-fetch-background-ownership-tests PROPERTIES
        LABELS "tilefinch;unit;network;media;psp;concurrency;sanitizer"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-fetch-background-chunk-tests
        tests/test_fetch_background_chunk.c)
    add_test(NAME tilefinch-fetch-background-chunk-tests
        COMMAND tilefinch-fetch-background-chunk-tests)
    set_tests_properties(tilefinch-fetch-background-chunk-tests PROPERTIES
        LABELS "tilefinch;unit;network;media;psp;sanitizer"
        TIMEOUT 30)

    # The PSP worker's WebSocket lane (src/fetch/background_websocket.inc)
    # against host builds of the pinned libcurl 8.22.0 and Mbed TLS 3.6.7
    # and a loopback server. The host transport links the system libcurl,
    # which may lack WebSocket support, so this test builds the pinned
    # archives from the offline transport cache
    # (scripts/fetch-psp-transport-deps.sh); the lane admits "ws,wss", and
    # curl refuses a wss it cannot serve, hence the TLS library. The test is
    # not registered when the cache lacks either archive.
    set(_ws_curl_archive "${TILEFINCH_PSP_TRANSPORT_CACHE}/curl-8.22.0.tar.xz")
    set(_ws_mbedtls_archive
        "${TILEFINCH_PSP_TRANSPORT_CACHE}/mbedtls-3.6.7.tar.bz2")
    if(NOT PSP AND EXISTS "${_ws_curl_archive}"
       AND EXISTS "${_ws_mbedtls_archive}")
        include(ExternalProject)
        set(_ws_curl_prefix "${CMAKE_CURRENT_BINARY_DIR}/host-ws-curl")
        set(_ws_curl_library
            "${_ws_curl_prefix}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}curl${CMAKE_STATIC_LIBRARY_SUFFIX}")
        set(_ws_mbedtls_libraries
            "${_ws_curl_prefix}/lib/libmbedtls.a"
            "${_ws_curl_prefix}/lib/libmbedx509.a"
            "${_ws_curl_prefix}/lib/libmbedcrypto.a")
        ExternalProject_Add(tilefinch_host_ws_mbedtls
            URL "${_ws_mbedtls_archive}"
            URL_HASH SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            PREFIX "${CMAKE_CURRENT_BINARY_DIR}/host-ws-mbedtls-build"
            INSTALL_DIR "${_ws_curl_prefix}"
            PATCH_COMMAND "${CMAKE_COMMAND}"
                "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
                "-DPATCH_FILE=${TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH}"
                "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
            CMAKE_ARGS
                "-DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>"
                "-DCMAKE_BUILD_TYPE=Release"
                "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DCMAKE_INSTALL_LIBDIR=lib"
                "-DMBEDTLS_USER_CONFIG_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/mbedtls_safety_config.h"
                -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF
            BUILD_BYPRODUCTS ${_ws_mbedtls_libraries})
        ExternalProject_Add_Step(tilefinch_host_ws_mbedtls patch-file
            COMMAND "${CMAKE_COMMAND}" -E true
            DEPENDS "${TILEFINCH_MBEDTLS_CLIENT_SAFETY_PATCH}"
            DEPENDERS download INDEPENDENT TRUE)
        ExternalProject_Add_Step(tilefinch_host_ws_mbedtls safety-config
            COMMAND "${CMAKE_COMMAND}" -E true
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/mbedtls_safety_config.h"
            DEPENDERS configure)
        tilefinch_add_test_binary(tilefinch-mbedtls-client-safety-tests
            tests/test_mbedtls_client_safety.c)
        add_dependencies(tilefinch-mbedtls-client-safety-tests
            tilefinch_host_ws_mbedtls)
        target_include_directories(tilefinch-mbedtls-client-safety-tests PRIVATE
            "${_ws_curl_prefix}/include"
            "${CMAKE_CURRENT_BINARY_DIR}/host-ws-mbedtls-build/src/tilefinch_host_ws_mbedtls/library")
        target_compile_definitions(tilefinch-mbedtls-client-safety-tests PRIVATE
            "MBEDTLS_USER_CONFIG_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/mbedtls_safety_config.h\"")
        target_link_libraries(tilefinch-mbedtls-client-safety-tests PRIVATE
            ${_ws_mbedtls_libraries})
        add_test(NAME tilefinch-mbedtls-client-safety-tests
            COMMAND tilefinch-mbedtls-client-safety-tests)
        set_tests_properties(tilefinch-mbedtls-client-safety-tests PROPERTIES
            LABELS "tilefinch;unit;security;tls" TIMEOUT 30)
        # The SubtleCrypto primitives over Mbed TLS, the PSP's backend.
        tilefinch_add_test_binary(tilefinch-web-crypto-mbedtls-tests
            tests/test_web_crypto.c src/web_crypto.c)
        add_dependencies(tilefinch-web-crypto-mbedtls-tests
            tilefinch_host_ws_mbedtls)
        target_include_directories(tilefinch-web-crypto-mbedtls-tests PRIVATE
            include internal/include "${_ws_curl_prefix}/include")
        target_compile_definitions(tilefinch-web-crypto-mbedtls-tests PRIVATE
            TILEFINCH_WEB_CRYPTO_MBEDTLS=1 TILEFINCH_WEB_CRYPTO_VECTORS_ONLY=1
            "MBEDTLS_USER_CONFIG_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/mbedtls_safety_config.h\"")
        target_link_libraries(tilefinch-web-crypto-mbedtls-tests PRIVATE
            "${_ws_curl_prefix}/lib/libmbedcrypto.a")
        add_test(NAME tilefinch-web-crypto-mbedtls-tests
            COMMAND tilefinch-web-crypto-mbedtls-tests)
        set_tests_properties(tilefinch-web-crypto-mbedtls-tests PROPERTIES
            LABELS "tilefinch;unit;security" TIMEOUT 30)
        ExternalProject_Add(tilefinch_host_ws_curl
            DEPENDS tilefinch_host_ws_mbedtls
            URL "${_ws_curl_archive}"
            URL_HASH SHA256=f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            PREFIX "${CMAKE_CURRENT_BINARY_DIR}/host-ws-curl-build"
            INSTALL_DIR "${_ws_curl_prefix}"
            PATCH_COMMAND
                "${CMAKE_COMMAND}"
                "-DPATCH_SOURCE_DIR=<SOURCE_DIR>"
                "-DPATCH_FILE=${TILEFINCH_CURL_SCHEME_PATCH}"
                "-DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake"
            CMAKE_ARGS
                "-DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>"
                "-DCMAKE_BUILD_TYPE=Release"
                "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
                "-DCMAKE_INSTALL_LIBDIR=lib"
                -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON
                -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF
                -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF
                -DENABLE_CURL_MANUAL=OFF -DBUILD_EXAMPLES=OFF
                -DCURL_ENABLE_SSL=ON -DCURL_USE_MBEDTLS=ON -DCURL_USE_OPENSSL=OFF
                "-DMBEDTLS_INCLUDE_DIR=<INSTALL_DIR>/include"
                "-DMBEDTLS_LIBRARY=<INSTALL_DIR>/lib/libmbedtls.a"
                "-DMBEDX509_LIBRARY=<INSTALL_DIR>/lib/libmbedx509.a"
                "-DMBEDCRYPTO_LIBRARY=<INSTALL_DIR>/lib/libmbedcrypto.a"
                -DCURL_DISABLE_WEBSOCKETS=OFF -DHTTP_ONLY=OFF
                -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none
                -DCURL_USE_PKGCONFIG=OFF -DCURL_USE_LIBPSL=OFF
                -DCURL_USE_LIBSSH2=OFF -DCURL_USE_GSSAPI=OFF
                -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF -DUSE_APPLE_IDN=OFF
                -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF
                -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_FTP=ON
                -DCURL_DISABLE_SMTP=ON -DCURL_DISABLE_IMAP=ON
                -DCURL_DISABLE_POP3=ON -DCURL_DISABLE_RTSP=ON
                -DCURL_DISABLE_TELNET=ON -DCURL_DISABLE_TFTP=ON
                -DCURL_DISABLE_MQTT=ON -DCURL_DISABLE_DICT=ON
                -DCURL_DISABLE_GOPHER=ON -DCURL_DISABLE_SMB=ON
                -DCURL_DISABLE_FILE=ON
            BUILD_BYPRODUCTS "${_ws_curl_library}")
        ExternalProject_Add_Step(tilefinch_host_ws_curl patch-file
            COMMAND "${CMAKE_COMMAND}" -E true
            DEPENDS "${TILEFINCH_CURL_SCHEME_PATCH}"
            DEPENDERS download
            INDEPENDENT TRUE)
        ExternalProject_Get_Property(tilefinch_host_ws_curl SOURCE_DIR BINARY_DIR)
        tilefinch_add_test_binary(tilefinch-curl-session-key-tests
            tests/test_curl_session_key.c)
        add_dependencies(tilefinch-curl-session-key-tests tilefinch_host_ws_curl)
        target_include_directories(tilefinch-curl-session-key-tests SYSTEM BEFORE
            PRIVATE "${SOURCE_DIR}/include" "${BINARY_DIR}/lib" "${SOURCE_DIR}/lib"
                    "${_ws_curl_prefix}/include")
        target_compile_definitions(tilefinch-curl-session-key-tests PRIVATE
            BUILDING_LIBCURL HAVE_CONFIG_H CURL_STATICLIB)
        target_link_libraries(tilefinch-curl-session-key-tests PRIVATE
            "${_ws_curl_library}" ${_ws_mbedtls_libraries} Threads::Threads)
        if(APPLE)
            target_link_libraries(tilefinch-curl-session-key-tests PRIVATE
                "-framework SystemConfiguration" "-framework CoreFoundation"
                "-framework CoreServices")
        endif()
        add_test(NAME tilefinch-curl-session-key-tests COMMAND tilefinch-curl-session-key-tests)
        set_tests_properties(tilefinch-curl-session-key-tests PROPERTIES
            LABELS "tilefinch;unit;network;tls" TIMEOUT 30)
        tilefinch_add_test_binary(tilefinch-websocket-loopback-tests
            tests/test_websocket_worker_loopback.c
            src/fetch_websocket_frames.c)
        add_dependencies(tilefinch-websocket-loopback-tests
            tilefinch_host_ws_curl)
        # The pinned headers must win over any system <curl/curl.h>.
        target_include_directories(tilefinch-websocket-loopback-tests BEFORE
            PRIVATE "${_ws_curl_prefix}/include")
        target_include_directories(tilefinch-websocket-loopback-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/internal/include)
        target_compile_definitions(tilefinch-websocket-loopback-tests
            PRIVATE CURL_STATICLIB _GNU_SOURCE)
        target_link_libraries(tilefinch-websocket-loopback-tests PRIVATE
            "${_ws_curl_library}" ${_ws_mbedtls_libraries} Threads::Threads)
        if(APPLE)
            target_link_libraries(tilefinch-websocket-loopback-tests PRIVATE
                "-framework SystemConfiguration" "-framework CoreFoundation"
                "-framework CoreServices")
        endif()
        add_test(NAME tilefinch-websocket-loopback-tests
            COMMAND tilefinch-websocket-loopback-tests)
        set_tests_properties(tilefinch-websocket-loopback-tests PROPERTIES
            LABELS "tilefinch;unit;network;psp" TIMEOUT 60)
    endif()

    tilefinch_add_test_binary(tilefinch-psp-media-ownership-tests
        tests/test_psp_media_ownership.c)
    target_include_directories(tilefinch-psp-media-ownership-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(tilefinch-psp-media-ownership-tests
        PRIVATE Threads::Threads)
    add_test(NAME tilefinch-psp-media-ownership-tests
        COMMAND tilefinch-psp-media-ownership-tests)
    # Two threads hand 100,000 frames back and forth, waiting with
    # sched_yield(). The run is 0.2 s of CPU; its wall time is the number of
    # hand-offs times scheduling latency, which a loaded host stretches (on
    # macOS a yield depresses the caller's priority for a quantum). Observed:
    # 2-19 s for one instance at load averages of 80-175, 58-94 s for eight
    # at once, and a 30 s timeout in a -j8 suite run at load 170.
    set_tests_properties(tilefinch-psp-media-ownership-tests PROPERTIES
        LABELS "tilefinch;unit;media;psp;concurrency;sanitizer"
        TIMEOUT 300)

    # The same stress under ThreadSanitizer. The plain binary can only catch
    # a race that happens to corrupt a picture; this one reports any slot
    # field the two threads touch without the state word ordering them,
    # whether or not the bytes it read were wrong -- which is how the take's
    # epoch read of a writer-owned FREE slot was found. Host-only, and only
    # where the compiler links -fsanitize=thread and no other sanitizer is in
    # the global flags (TSan cannot share a binary with ASan, so the sanitize
    # preset keeps its ASan/UBSan copy above and skips this one). Under TSan
    # the 100,000 hand-offs take well under a second unloaded.
    if(NOT PSP AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize")
        include(CheckCSourceCompiles)
        set(_tilefinch_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
        set(_tilefinch_saved_required_link "${CMAKE_REQUIRED_LINK_OPTIONS}")
        set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -fsanitize=thread")
        set(CMAKE_REQUIRED_LINK_OPTIONS
            ${CMAKE_REQUIRED_LINK_OPTIONS} -fsanitize=thread)
        check_c_source_compiles(
            "#include <pthread.h>
             static void *run(void *p) { return p; }
             int main(void) { pthread_t t; pthread_create(&t, 0, run, 0);
                              return pthread_join(t, 0); }"
            TILEFINCH_HOST_HAS_TSAN)
        set(CMAKE_REQUIRED_FLAGS "${_tilefinch_saved_required_flags}")
        set(CMAKE_REQUIRED_LINK_OPTIONS "${_tilefinch_saved_required_link}")
        unset(_tilefinch_saved_required_flags)
        unset(_tilefinch_saved_required_link)
    endif()
    if(TILEFINCH_HOST_HAS_TSAN AND NOT PSP
       AND NOT CMAKE_C_FLAGS MATCHES "-fsanitize")
        tilefinch_add_test_binary(tilefinch-psp-media-ownership-tsan-tests
            tests/test_psp_media_ownership.c)
        target_include_directories(tilefinch-psp-media-ownership-tsan-tests
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_options(tilefinch-psp-media-ownership-tsan-tests
            PRIVATE -fsanitize=thread -g -fno-omit-frame-pointer)
        target_link_options(tilefinch-psp-media-ownership-tsan-tests
            PRIVATE -fsanitize=thread)
        target_link_libraries(tilefinch-psp-media-ownership-tsan-tests
            PRIVATE Threads::Threads)
        add_test(NAME tilefinch-psp-media-ownership-tsan-tests
            COMMAND tilefinch-psp-media-ownership-tsan-tests)
        # halt_on_error turns the first report into a failing exit rather
        # than a warning after "all checks passed".
        set_tests_properties(tilefinch-psp-media-ownership-tsan-tests
            PROPERTIES
            LABELS "tilefinch;unit;media;psp;concurrency;sanitizer;tsan"
            ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1:exitcode=66"
            TIMEOUT 300)
    endif()

    tilefinch_add_test_binary(tilefinch-psp-media-state-tests
        tests/test_psp_media_state.c)
    target_link_libraries(tilefinch-psp-media-state-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-media-state-tests
        COMMAND tilefinch-psp-media-state-tests)
    set_tests_properties(tilefinch-psp-media-state-tests PROPERTIES
        LABELS "tilefinch;unit;media;psp;state"
        TIMEOUT 30)

    # Rule 2 as a gate: the unlocked Budget ledger aborts host tests when a
    # thread other than its owner mutates it. This binary provokes the
    # violation deliberately, with the abort disabled.
    tilefinch_add_test_binary(tilefinch-budget-owner-tests
        tests/test_budget_owner.c)
    # The test creates threads itself, independent of how the core links.
    target_link_libraries(tilefinch-budget-owner-tests
        PRIVATE tilefinch_core Threads::Threads)
    add_test(NAME tilefinch-budget-owner-tests
        COMMAND tilefinch-budget-owner-tests)
    set_tests_properties(tilefinch-budget-owner-tests PROPERTIES
        LABELS "tilefinch;unit;budget"
        TIMEOUT 30)

    # The resident loop's optional pumps are admitted through one declared
    # policy table. The test proves table order, each admission rule, and the
    # exact set of pump pairs able to contend for one resource in a frame.
    tilefinch_add_test_binary(tilefinch-frame-pumps-tests
        tests/test_frame_pumps.c)
    target_link_libraries(tilefinch-frame-pumps-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-frame-pumps-tests
        COMMAND tilefinch-frame-pumps-tests)
    set_tests_properties(tilefinch-frame-pumps-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 60)

    # The probe macros (src/tf_probe.h): gone with their arguments unless
    # validation logging is on, one call when it is.
    tilefinch_add_test_binary(tilefinch-probe-tests
        tests/test_tf_probe.c tests/test_tf_probe_on.c)
    target_include_directories(tilefinch-probe-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME tilefinch-probe-tests COMMAND tilefinch-probe-tests)
    set_tests_properties(tilefinch-probe-tests PROPERTIES
        LABELS "tilefinch;unit;architecture" TIMEOUT 10)

    # The work ledger behind tilefinch-loop-work: exclusive nested kinds,
    # the counted thread only, nothing while disabled.
    tilefinch_add_test_binary(tilefinch-work-ledger-tests
        tests/test_work_ledger.c)
    target_link_libraries(tilefinch-work-ledger-tests
        PRIVATE tilefinch_core Threads::Threads)
    add_test(NAME tilefinch-work-ledger-tests
        COMMAND tilefinch-work-ledger-tests)
    set_tests_properties(tilefinch-work-ledger-tests PROPERTIES
        LABELS "tilefinch;unit;state"
        TIMEOUT 10)

    # The script split behind tilefinch-script-split and the checkpoint
    # record's split fields: time inside script only, exclusive nested
    # kinds, poll attribution, the counted thread only.
    tilefinch_add_test_binary(tilefinch-script-split-tests
        tests/test_script_split.c)
    target_link_libraries(tilefinch-script-split-tests
        PRIVATE tilefinch_core Threads::Threads)
    add_test(NAME tilefinch-script-split-tests
        COMMAND tilefinch-script-split-tests)
    set_tests_properties(tilefinch-script-split-tests PROPERTIES
        LABELS "tilefinch;unit;state"
        TIMEOUT 10)
    tilefinch_add_test_binary(tilefinch-script-census-tests
        tests/test_script_census.c)
    target_link_libraries(tilefinch-script-census-tests
        PRIVATE tilefinch_core Threads::Threads)
    add_test(NAME tilefinch-script-census-tests
        COMMAND tilefinch-script-census-tests)
    set_tests_properties(tilefinch-script-census-tests PROPERTIES
        LABELS "tilefinch;unit;state;performance" TIMEOUT 10)

    # The background update check's state machine is pure data shared with
    # the PSP frontend; its eligibility and sign-in pause rules live here.
    tilefinch_add_test_binary(tilefinch-psp-update-check-tests
        tests/test_psp_update_check.c)
    target_link_libraries(tilefinch-psp-update-check-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-update-check-tests
        COMMAND tilefinch-psp-update-check-tests)
    set_tests_properties(tilefinch-psp-update-check-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 10)

    # When a streaming load preview is (re)built and how deep: the pure
    # state machine behind navigation's pre-EOF previews.
    tilefinch_add_test_binary(tilefinch-preview-policy-tests
        tests/test_preview_policy.c)
    target_link_libraries(tilefinch-preview-policy-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-preview-policy-tests
        COMMAND tilefinch-preview-policy-tests)
    set_tests_properties(tilefinch-preview-policy-tests PROPERTIES
        LABELS "tilefinch;unit;state"
        TIMEOUT 10)

    # Where a button press goes while the PSP input supervisor owns input
    # (loading page, page service, media); pure routing behind the
    # supervisor tick.
    tilefinch_add_test_binary(tilefinch-psp-input-route-tests
        tests/test_psp_input_route.c)
    target_link_libraries(tilefinch-psp-input-route-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-input-route-tests
        COMMAND tilefinch-psp-input-route-tests)
    set_tests_properties(tilefinch-psp-input-route-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 10)

    # What a page press ends in, from src/psp_app/psp_app_page_press.inc: a
    # real engine's refused form and the status it leaves on a real PspUiState.
    tilefinch_add_test_binary(tilefinch-psp-page-press-tests
        tests/test_psp_page_press.c)
    target_link_libraries(tilefinch-psp-page-press-tests
        PRIVATE tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-page-press-tests
        COMMAND tilefinch-psp-page-press-tests)
    set_tests_properties(tilefinch-psp-page-press-tests PROPERTIES
        LABELS "tilefinch;unit;psp;ui"
        TIMEOUT 30)

    # The media session's presentation gate
    # (psp_media_presentation_gate.h): startup preroll, seek floor and
    # audio hold.
    tilefinch_add_test_binary(tilefinch-psp-media-presentation-gate-tests
        tests/test_psp_media_presentation_gate.c)
    target_link_libraries(tilefinch-psp-media-presentation-gate-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-media-presentation-gate-tests
        COMMAND tilefinch-psp-media-presentation-gate-tests)
    set_tests_properties(tilefinch-psp-media-presentation-gate-tests
        PROPERTIES LABELS "tilefinch;unit;psp;state" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-media-resume-tests
        tests/test_psp_media_resume.c src/psp_media_resume.c)
    target_link_libraries(tilefinch-psp-media-resume-tests
        PRIVATE tilefinch_core tilefinch_psp_ui)
    target_compile_definitions(tilefinch-psp-media-resume-tests PRIVATE
        media_playback_audio_cursor_us=test_resume_audio_cursor)
    add_test(NAME tilefinch-psp-media-resume-tests
        COMMAND tilefinch-psp-media-resume-tests)
    set_tests_properties(tilefinch-psp-media-resume-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state" TIMEOUT 10)

    # The media session's scrub and pending-target machines
    tilefinch_add_test_binary(tilefinch-psp-media-retry-tests
        tests/test_psp_media_retry.c src/psp_media_retry.c)
    target_link_libraries(tilefinch-psp-media-retry-tests
        PRIVATE tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-media-retry-tests
        COMMAND tilefinch-psp-media-retry-tests)
    set_tests_properties(tilefinch-psp-media-retry-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state" TIMEOUT 10)

    # (psp_media_scrub.h): what the user asked of the timeline across
    # pipeline rebuilds.
    tilefinch_add_test_binary(tilefinch-psp-media-scrub-tests
        tests/test_psp_media_scrub.c)
    target_link_libraries(tilefinch-psp-media-scrub-tests
        PRIVATE tilefinch_core tilefinch_psp_ui)
    add_test(NAME tilefinch-psp-media-scrub-tests
        COMMAND tilefinch-psp-media-scrub-tests)
    set_tests_properties(tilefinch-psp-media-scrub-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 10)

    # The PSP DNS stub's pure half (src/psp_dns_stub.h): query encoding,
    # reply validation, compression and CNAME bounds, retransmit schedule.
    tilefinch_add_test_binary(tilefinch-psp-dns-stub-tests
        tests/test_psp_dns_stub.c)
    add_test(NAME tilefinch-psp-dns-stub-tests
        COMMAND tilefinch-psp-dns-stub-tests)
    set_tests_properties(tilefinch-psp-dns-stub-tests PROPERTIES
        LABELS "tilefinch;unit;psp;network"
        TIMEOUT 10)

    # The PSP TLS entropy source's pure half (src/psp_entropy_pool.h):
    # predictor-based credit, pool framing and ratchet, seed-file format.
    tilefinch_add_test_binary(tilefinch-psp-entropy-pool-tests
        tests/test_psp_entropy_pool.c
        src/psp_entropy_pool.c
        src/sha256.c)
    target_include_directories(tilefinch-psp-entropy-pool-tests
        PRIVATE include internal/include)
    add_test(NAME tilefinch-psp-entropy-pool-tests
        COMMAND tilefinch-psp-entropy-pool-tests)
    set_tests_properties(tilefinch-psp-entropy-pool-tests PROPERTIES
        LABELS "tilefinch;unit;psp;network;security"
        TIMEOUT 10)

    if(NOT PSP)
        # The validation-only raw entropy-sample capture
        # (src/psp_entropy_capture.h): the TFER encoder and config parser;
        # src/psp_entropy.c built on the host with its capture hooks over a
        # modelled clock, read back by tools/entropy_capture_report.py; and
        # the same file built as shipping, which must carry no capture code.
        set(_tilefinch_entropy_stubs
            "${CMAKE_CURRENT_BINARY_DIR}/psp-entropy-host-stubs")
        file(WRITE "${_tilefinch_entropy_stubs}/pspkernel.h"
            "#include <stddef.h>\n#include <stdint.h>\n"
            "typedef int SceUID;\n"
            "SceUID sceKernelCreateSema(const char *, int, int, int, void *);\n"
            "int sceKernelWaitSema(SceUID, int, unsigned *);\n"
            "int sceKernelPollSema(SceUID, int);\n"
            "int sceKernelSignalSema(SceUID, int);\n"
            "int64_t sceKernelGetSystemTimeWide(void);\n"
            "unsigned sceKernelGetSystemTimeLow(void);\n"
            "int sceKernelDelayThread(unsigned);\n"
            "int sceKernelGetThreadId(void);\n"
            "size_t sceKernelTotalFreeMemSize(void);\n"
            "void sceKernelDcacheWritebackInvalidateRange(const void *, unsigned);\n")
        foreach(_stub pspsysmem.h pspthreadman.h psputils.h)
            file(WRITE "${_tilefinch_entropy_stubs}/${_stub}" "")
        endforeach()
        tilefinch_add_test_binary(tilefinch-psp-entropy-capture-tests
            tests/test_psp_entropy_capture.c
            src/psp_entropy_capture.c)
        add_test(NAME tilefinch-psp-entropy-capture-tests
            COMMAND tilefinch-psp-entropy-capture-tests)
        set_tests_properties(tilefinch-psp-entropy-capture-tests PROPERTIES
            LABELS "tilefinch;unit;psp;security"
            TIMEOUT 10)
        tilefinch_add_test_binary(tilefinch-psp-entropy-capture-driver
            tests/psp_entropy_capture_driver.c
            src/psp_entropy_capture.c
            src/psp_entropy_pool.c
            src/sha256.c)
        target_include_directories(tilefinch-psp-entropy-capture-driver
            BEFORE PRIVATE "${_tilefinch_entropy_stubs}" src include internal/include)
        target_compile_definitions(tilefinch-psp-entropy-capture-driver
            PRIVATE TILEFINCH_PSP_ENTROPY_CAPTURE=1)
        add_library(tilefinch-psp-entropy-shipping-probe OBJECT
            src/psp_entropy.c)
        target_include_directories(tilefinch-psp-entropy-shipping-probe
            BEFORE PRIVATE "${_tilefinch_entropy_stubs}" src include internal/include)
        add_test(NAME tilefinch-entropy-capture-report-tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_entropy_capture_report.py"
                    $<TARGET_FILE:tilefinch-psp-entropy-capture-driver>
                    "$<TARGET_OBJECTS:tilefinch-psp-entropy-shipping-probe>")
        set_tests_properties(tilefinch-entropy-capture-report-tests PROPERTIES
            LABELS "tilefinch;unit;psp;security;tooling"
            TIMEOUT 120)
    endif()

    # Load-time reach and scroll responsiveness, reported by validation
    # builds; pure data shared with the PSP frontend.
    tilefinch_add_test_binary(tilefinch-psp-load-experience-tests
        tests/test_psp_load_experience.c)
    target_link_libraries(tilefinch-psp-load-experience-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-load-experience-tests
        COMMAND tilefinch-psp-load-experience-tests)
    set_tests_properties(tilefinch-psp-load-experience-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 10)

    # The emulator scenario that exercises the restore pumps boots from a
    # checked-in Memory Stick seed. Loading it here with the shipping readers
    # turns a format change into a host failure; inside PPSSPP a stale seed
    # would only look like a restore with nothing to do.
    tilefinch_add_test_binary(tilefinch-site-data-fixture
        tests/tools/site_data_fixture.c)
    target_link_libraries(tilefinch-site-data-fixture
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-site-data-fixture-tests
        COMMAND tilefinch-site-data-fixture --check
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ppsspp-site-data)
    set_tests_properties(tilefinch-site-data-fixture-tests PROPERTIES
        LABELS "tilefinch;unit;psp;state"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-network-supervisor-tests
        tests/test_psp_network_supervisor.c)
    target_link_libraries(tilefinch-psp-network-supervisor-tests
        PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-network-supervisor-tests
        COMMAND tilefinch-psp-network-supervisor-tests)
    set_tests_properties(tilefinch-psp-network-supervisor-tests PROPERTIES
        LABELS "tilefinch;unit;network;psp;state"
        TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-network-restart-tests
        tests/test_psp_network_restart.c)
    target_link_libraries(tilefinch-psp-network-restart-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-network-restart-tests
        COMMAND tilefinch-psp-network-restart-tests)
    set_tests_properties(tilefinch-psp-network-restart-tests PROPERTIES
        LABELS "tilefinch;unit;network;psp;state" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-multiplayer-lifecycle-tests
        tests/test_psp_multiplayer_lifecycle.c)
    target_link_libraries(tilefinch-psp-multiplayer-lifecycle-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-multiplayer-lifecycle-tests
        COMMAND tilefinch-psp-multiplayer-lifecycle-tests)
    set_tests_properties(tilefinch-psp-multiplayer-lifecycle-tests PROPERTIES
        LABELS "tilefinch;unit;network;psp;state" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-psp-clock-worker-lifecycle-tests
        tests/test_psp_clock_worker_lifecycle.c)
    target_include_directories(tilefinch-psp-clock-worker-lifecycle-tests PRIVATE include internal/include)
    add_test(NAME tilefinch-psp-clock-worker-lifecycle-tests
        COMMAND tilefinch-psp-clock-worker-lifecycle-tests)
    set_tests_properties(tilefinch-psp-clock-worker-lifecycle-tests PROPERTIES
        LABELS "tilefinch;unit;power;psp;state" TIMEOUT 10)

    tilefinch_add_test_binary(tilefinch-psp-multiplayer-protocol-state-tests
        tests/test_psp_multiplayer_protocol_state.c)
    target_link_libraries(tilefinch-psp-multiplayer-protocol-state-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-psp-multiplayer-protocol-state-tests
        COMMAND tilefinch-psp-multiplayer-protocol-state-tests)
    set_tests_properties(tilefinch-psp-multiplayer-protocol-state-tests PROPERTIES
        LABELS "tilefinch;unit;network;psp;state" TIMEOUT 30)

    tilefinch_add_test_binary(tilefinch-captive-portal-tests
        tests/test_captive_portal.c)
    target_link_libraries(tilefinch-captive-portal-tests PRIVATE tilefinch_core)
    add_test(NAME tilefinch-captive-portal-tests
        COMMAND tilefinch-captive-portal-tests)
    set_tests_properties(tilefinch-captive-portal-tests PROPERTIES
        LABELS "tilefinch;unit;network;security"
        TIMEOUT 30)

    add_test(NAME tilefinch-memory-ledger-tests
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memory_ledger.sh)
    set_tests_properties(tilefinch-memory-ledger-tests PROPERTIES
        LABELS "tilefinch;unit;allocator;acceptance"
        TIMEOUT 10)

    # Python is required above for host test registration.
    if(NOT PSP)
        add_test(NAME tilefinch-psp-startup-bundle-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_psp_startup_bundle.py)
        set_tests_properties(tilefinch-psp-startup-bundle-tests PROPERTIES
            LABELS "tilefinch;unit;psp;update;tooling" TIMEOUT 15)
        add_test(NAME tilefinch-swdec-bench-script-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_swdec_bench_scripts.py)
        set_tests_properties(tilefinch-swdec-bench-script-tests PROPERTIES
            LABELS "tilefinch;unit;swdec;tooling" TIMEOUT 60)
        add_test(NAME tilefinch-js-bench-device-script-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_js_bench_device_script.py)
        set_tests_properties(tilefinch-js-bench-device-script-tests PROPERTIES
            LABELS "tilefinch;unit;tooling" TIMEOUT 30)
        add_test(NAME tilefinch-quickjs-pgo-training-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_quickjs_pgo_training.py)
        set_tests_properties(tilefinch-quickjs-pgo-training-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;tooling;release" TIMEOUT 10)
        add_test(NAME tilefinch-quickjs-pgo-source-dir-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_quickjs_pgo_source_dir.py
                ${CMAKE_COMMAND})
        set_tests_properties(tilefinch-quickjs-pgo-source-dir-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;tooling;release" TIMEOUT 20)
        add_test(NAME tilefinch-quickjs-pgo-size-check-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_quickjs_pgo_size_check.py)
        set_tests_properties(tilefinch-quickjs-pgo-size-check-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;tooling;release" TIMEOUT 20)
        add_test(NAME tilefinch-execution-census-report-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_execution_census_report.py)
        set_tests_properties(tilefinch-execution-census-report-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;performance;tooling"
            TIMEOUT 10)
        add_test(NAME tilefinch-candidate-acceptance-runner-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_candidate_acceptance_runner.py)
        set_tests_properties(tilefinch-candidate-acceptance-runner-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling"
            TIMEOUT 10)
        add_test(NAME tilefinch-reference-frame-tools-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_frame_tools.py)
        set_tests_properties(tilefinch-reference-frame-tools-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling"
            TIMEOUT 10)
        add_test(NAME tilefinch-text-metrics-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_text_metrics.py
                $<TARGET_FILE:psp-browser-interactive-lab>)
        set_tests_properties(tilefinch-text-metrics-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;font;layout"
            TIMEOUT 20)
        add_test(NAME tilefinch-fast-array-growth-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fast_array_growth.py
                $<TARGET_FILE:psp-browser-interactive-lab>
                ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/fast-array-growth.html)
        set_tests_properties(tilefinch-fast-array-growth-tests PROPERTIES
            LABELS "tilefinch;unit;javascript;allocator;performance"
            TIMEOUT 30)
        add_test(NAME tilefinch-visual-scenario-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_visual_scenarios.py)
        # About 2 s alone; 10 s timed out at load 30.
        set_tests_properties(tilefinch-visual-scenario-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling"
            TIMEOUT 60)
        add_test(NAME tilefinch-search-form-visual-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_search_form_visual.py
                $<TARGET_FILE:psp-browser-lab>
                ${CMAKE_CURRENT_BINARY_DIR}/search-form-visual)
        set_tests_properties(tilefinch-search-form-visual-tests PROPERTIES
            LABELS "tilefinch;acceptance;visual;layout"
            TIMEOUT 30)
        add_test(NAME tilefinch-fidelity-scoreboard-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fidelity_scoreboard.py)
        set_tests_properties(tilefinch-fidelity-scoreboard-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;fidelity"
            TIMEOUT 10)
        # The fidelity oracle is defined on the optimized lab; unoptimized
        # builds diverge in replay-driven image scheduling (see
        # docs/FIDELITY.md) and would ratchet against the wrong binary.
        if(CMAKE_BUILD_TYPE STREQUAL "Release")
        add_test(NAME tilefinch-fidelity-floor-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/run-fidelity-scoreboard.py
                --manifest ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/fidelity-scenarios.tsv
                --trace-root ${CMAKE_CURRENT_SOURCE_DIR}/fidelity/captures
                --reference-root ${CMAKE_CURRENT_SOURCE_DIR}/fidelity/references
                --work-dir ${CMAKE_CURRENT_SOURCE_DIR}/fidelity/floor-check
                --lab $<TARGET_FILE:psp-browser-lab>
                --jobs 4
                --check-floors ${CMAKE_CURRENT_SOURCE_DIR}/tests/fidelity-baselines.tsv)
        set_tests_properties(tilefinch-fidelity-floor-tests PROPERTIES
            LABELS "tilefinch;acceptance;tooling;fidelity"
            PROCESSORS 4
            SKIP_RETURN_CODE 77
            TIMEOUT 300)
        endif()
        add_test(NAME tilefinch-lab-layout-dump-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lab_layout_dump.py
                $<TARGET_FILE:psp-browser-lab>)
        set_tests_properties(tilefinch-lab-layout-dump-tests PROPERTIES
            LABELS "tilefinch;unit;tooling;layout;font"
            TIMEOUT 30)
        add_test(NAME tilefinch-counter-baseline-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_counter_baselines.py
                $<TARGET_FILE:psp-browser-lab>)
        set_tests_properties(tilefinch-counter-baseline-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;layout;style;performance"
            TIMEOUT 60)
        # The counter baseline above is the HOST lab, and it deliberately
        # excludes byte totals. This is the device half: what one hermetic
        # PSP boot is allowed to cost, measured under PPSSPP against
        # tests/psp-device-cost-baseline.tsv.
        #
        # It boots an emulator, so it is opt-in rather than part of the
        # default lane; it is still registered unconditionally so `ctest -N`
        # names it either way, and it skips (77) rather than failing when
        # PPSSPP or the validation EBOOT is absent.
        #
        #   cmake --preset psp -B build-preset-psp-validation \
        #       -DTILEFINCH_PSP_VALIDATION_LOG=ON
        #   cmake --build build-preset-psp-validation --target psp-browser-script
        #   cmake --preset release -DTILEFINCH_DEVICE_COST_GATE=ON
        #   ctest --test-dir build-preset-release -L device-cost \
        #       --output-on-failure
        add_test(NAME tilefinch-device-cost-tests
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run-ppsspp-device-cost.sh
                --build-dir ${TILEFINCH_DEVICE_COST_BUILD_DIR}
                --scenario start-page
                --runs 2
                --skip-when-missing)
        set_tests_properties(tilefinch-device-cost-tests PROPERTIES
            LABELS "tilefinch;acceptance;psp;device-cost;performance"
            SKIP_RETURN_CODE 77
            TIMEOUT 1200)
        if(NOT TILEFINCH_DEVICE_COST_GATE)
            set_tests_properties(tilefinch-device-cost-tests PROPERTIES
                DISABLED TRUE)
        endif()
        # CAVLC and CABAC clips at 416x234 and 426x240 decoded by the PSP
        # build under PPSSPP, frame CRCs against host FFmpeg:
        #   cmake --preset release -DTILEFINCH_SWDEC_CRC_GATE=ON \
        #       -DTILEFINCH_SWDEC_CRC_SOURCE_DIR=/path/to/prepared
        #   PSPDEV=... PPSSPP=... ctest --test-dir build-preset-release -L swdec
        add_test(NAME tilefinch-swdec-crc-tests
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/swdec-bench/crc-gate.sh
                "${TILEFINCH_SWDEC_CRC_SOURCE_DIR}"
                ${CMAKE_CURRENT_BINARY_DIR}/swdec-crc-gate)
        set_tests_properties(tilefinch-swdec-crc-tests PROPERTIES
            LABELS "tilefinch;acceptance;psp;swdec"
            SKIP_RETURN_CODE 77
            TIMEOUT 2400)
        if(NOT TILEFINCH_SWDEC_CRC_GATE)
            set_tests_properties(tilefinch-swdec-crc-tests PROPERTIES
                DISABLED TRUE)
        endif()
        add_test(NAME tilefinch-trace-replay-server-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_trace_replay_server.py)
        set_tests_properties(tilefinch-trace-replay-server-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;network"
            TIMEOUT 10)
        add_test(NAME tilefinch-reference-capture-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture.py)
        set_tests_properties(tilefinch-reference-capture-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;network"
            TIMEOUT 10)
        # The receipt checks need no browser; the browser classes skip
        # without Node/Playwright and then report Skipped (exit 77), so
        # they are registered apart.
        add_test(NAME tilefinch-reference-capture-receipt-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                CaptureReceiptTests)
        set_tests_properties(tilefinch-reference-capture-receipt-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling"
            TIMEOUT 30)
        add_test(NAME tilefinch-reference-capture-browser-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                BrowserCaptureTests)
        set_tests_properties(tilefinch-reference-capture-browser-tests PROPERTIES
            LABELS "tilefinch;acceptance;tooling;network;visual"
            TIMEOUT 120)
        add_test(NAME tilefinch-reference-query-browser-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                QueryBrowserCaptureTests)
        set_tests_properties(tilefinch-reference-query-browser-tests PROPERTIES
            LABELS "tilefinch;acceptance;tooling;network;visual"
            TIMEOUT 120)
        add_test(NAME tilefinch-reference-scroll-browser-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                ScrollSurfaceCaptureTests)
        add_test(NAME tilefinch-reference-worker-browser-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                WorkerCaptureTests)
        add_test(NAME tilefinch-reference-long-document-browser-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_capture_browser.py
                LongDocumentCaptureTests)
        set_tests_properties(tilefinch-reference-scroll-browser-tests
            tilefinch-reference-worker-browser-tests tilefinch-reference-long-document-browser-tests PROPERTIES
            LABELS "tilefinch;acceptance;tooling;network;visual"
            TIMEOUT 120)
        # Browser fixtures use bounded host-operation clocks. Do not run native
        # load generators beside them and turn contention into false timeouts.
        set_tests_properties(tilefinch-reference-capture-browser-tests
            tilefinch-reference-query-browser-tests tilefinch-reference-scroll-browser-tests
            tilefinch-reference-worker-browser-tests tilefinch-reference-long-document-browser-tests PROPERTIES
            RUN_SERIAL TRUE
            SKIP_RETURN_CODE 77)
        add_test(NAME tilefinch-native-capture-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_native_capture.py
                --lab $<TARGET_FILE:psp-browser-interactive-lab>
                --host-media $<TARGET_EXISTS:PkgConfig::TILEFINCH_FFMPEG>)
        set_tests_properties(tilefinch-native-capture-tests PROPERTIES
            LABELS "tilefinch;unit;acceptance;tooling;visual"
            TIMEOUT 30)
        if(PSP_BROWSER_LIBCURL_TRANSPORT)
            add_test(NAME tilefinch-trace-acquisition-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_trace_acquisition.py
                    $<TARGET_FILE:psp-browser-trace-acquire>
                    $<TARGET_FILE:psp-browser-trace-inventory>)
            set_tests_properties(tilefinch-trace-acquisition-tests PROPERTIES
                LABELS "tilefinch;unit;acceptance;tooling;security"
                TIMEOUT 150)
        endif()
    endif()

    # Non-test executables used by Python/interactive acceptance drivers.
    set(TILEFINCH_TEST_BINARY_TARGETS psp-browser-interactive-lab)
    if(TARGET tilefinch-offline-library-fixture)
        list(APPEND TILEFINCH_TEST_BINARY_TARGETS tilefinch-offline-library-fixture)
    endif()
    if(PSP_BROWSER_LIBCURL_TRANSPORT)
        list(APPEND TILEFINCH_TEST_BINARY_TARGETS
            psp-browser-trace-acquire psp-browser-trace-inventory)
    endif()

    if(PSP_BROWSER_BUILD_HOSTILE_PARSER_HARNESS)
        tilefinch_add_test_binary(tilefinch-hostile-parser-harness
            tests/test_hostile_parsers.c)
        list(APPEND TILEFINCH_TEST_BINARY_TARGETS
            tilefinch-hostile-parser-harness)
        target_link_libraries(tilefinch-hostile-parser-harness
            PRIVATE tilefinch_core)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(tilefinch-hostile-parser-harness PRIVATE
                -Wall -Wextra -Wpedantic -Werror=implicit-function-declaration)
        endif()
        add_test(NAME tilefinch-hostile-parser-tests
            COMMAND tilefinch-hostile-parser-harness
                --seed 0x535441474531 --iterations 64)
        set_tests_properties(tilefinch-hostile-parser-tests PROPERTIES
            LABELS "tilefinch;fuzz;sanitizer"
            TIMEOUT 120)
    endif()

    if(PSP_BROWSER_LIBCURL_TRANSPORT)
        # Python is required above for host test registration.
        if(NOT PSP)
            tilefinch_add_test_binary(tilefinch-fetch-redirect-tests
                tests/test_fetch_redirect.c)
            list(APPEND TILEFINCH_TEST_BINARY_TARGETS
                tilefinch-fetch-redirect-tests)
            target_link_libraries(tilefinch-fetch-redirect-tests PRIVATE tilefinch_core)
            add_test(NAME tilefinch-fetch-redirect-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fetch_redirect_test.py
                    $<TARGET_FILE:tilefinch-fetch-redirect-tests>)
            set_tests_properties(tilefinch-fetch-redirect-tests PROPERTIES
                LABELS "tilefinch;network;security"
                SKIP_RETURN_CODE 77
                TIMEOUT 20)

            # The media range source is the only FetchScheduler consumer that
            # issues, polls and installs its own responses, and the unit tests
            # substitute a synchronous transport that skips all of it. That gap
            # let a window install read its length out of an already-destroyed
            # response and cost a device cycle. This drives the real path
            # against a googlevideo-shaped loopback server.
            tilefinch_add_test_binary(tilefinch-media-http-range-tests
                tests/test_media_http_range.c)
            list(APPEND TILEFINCH_TEST_BINARY_TARGETS
                tilefinch-media-http-range-tests)
            target_link_libraries(tilefinch-media-http-range-tests
                PRIVATE tilefinch_core)
            add_test(NAME tilefinch-media-http-range-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_media_http_range_test.py
                    $<TARGET_FILE:tilefinch-media-http-range-tests>)
            set_tests_properties(tilefinch-media-http-range-tests PROPERTIES
                LABELS "tilefinch;network;media"
                SKIP_RETURN_CODE 77
                TIMEOUT 60)

            # Page audio's probe and MP3 stream against loopback stations:
            # a ranged file, an endless HTTP/1.0 mount and an ICY server.
            tilefinch_add_test_binary(tilefinch-media-mp3-stream-tests
                tests/test_media_mp3_stream.c)
            list(APPEND TILEFINCH_TEST_BINARY_TARGETS
                tilefinch-media-mp3-stream-tests)
            target_link_libraries(tilefinch-media-mp3-stream-tests
                PRIVATE tilefinch_core)
            add_test(NAME tilefinch-media-mp3-stream-tests
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_media_mp3_stream_test.py
                    $<TARGET_FILE:tilefinch-media-mp3-stream-tests>)
            set_tests_properties(tilefinch-media-mp3-stream-tests PROPERTIES
                LABELS "tilefinch;network;media"
                TIMEOUT 120)
        endif()
    endif()

    add_test(NAME interactive-loop-tests
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/run-interactive-acceptance.sh
            ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}/interactive-acceptance)
    set_tests_properties(interactive-loop-tests PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 30)

    add_test(NAME tilefinch-private-interactive-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_private_interactive_lab.py
            $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-private-interactive-tests PROPERTIES
        LABELS "tilefinch;lab"
        TIMEOUT 60)

    add_test(NAME tilefinch-lab-image-queue-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lab_image_queue.py
            $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-lab-image-queue-tests PROPERTIES
        LABELS "tilefinch;lab"
        TIMEOUT 60)

    add_test(NAME tilefinch-census-capture-drain-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_census_capture_drain.py
            $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-census-capture-drain-tests PROPERTIES
        LABELS "tilefinch;lab;tooling"
        TIMEOUT 60)

    add_test(NAME tilefinch-dom-layout-correctness-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dom_layout_correctness.py
            $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-dom-layout-correctness-tests PROPERTIES
        LABELS "tilefinch;lab"
        TIMEOUT 60)

    add_test(NAME tilefinch-web-state-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab>)
    set_tests_properties(tilefinch-web-state-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)
    add_test(NAME tilefinch-web-storage-dom-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab> --extended)
    set_tests_properties(tilefinch-web-storage-dom-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)
    add_test(NAME tilefinch-web-layout-lifecycle-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab> --layout-lifecycle)
    set_tests_properties(tilefinch-web-layout-lifecycle-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)
    add_test(NAME tilefinch-web-geometry-storage-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab> --geometry-storage)
    set_tests_properties(tilefinch-web-geometry-storage-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)
    add_test(NAME tilefinch-web-flex-grid-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab> --flex-grid)
    set_tests_properties(tilefinch-web-flex-grid-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)
    add_test(NAME tilefinch-web-correctness-js-regressions-tests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_state_regressions.py
            $<TARGET_FILE:psp-browser-interactive-lab> --correctness-js)
    set_tests_properties(tilefinch-web-correctness-js-regressions-tests PROPERTIES
        LABELS "tilefinch;lab" TIMEOUT 60)

    add_test(NAME selected-web-platform-tests
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/run-web-platform-correctness.sh
            ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}/selected-web-platform)
    set_tests_properties(selected-web-platform-tests PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 30)

    if(NOT PSP)
        add_test(NAME tilefinch-upstream-wpt-runner-tests
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_upstream_wpt_runner.py)
        set_tests_properties(tilefinch-upstream-wpt-runner-tests PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            LABELS "tilefinch;unit;wpt"
            TIMEOUT 10)
    endif()

    add_test(NAME pressure-profile-tests
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/run-pressure-qualification.sh
            ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}/pressure-qualification)
    set_tests_properties(pressure-profile-tests PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 30)

    # Lab scenarios: the lab binaries driven by a fixture (and usually a
    # command file), judged by their output. Their PASS/FAIL expression lists
    # are spelled out per test because regex lists do not survive being
    # forwarded through a CMake function; the shared label is applied once,
    # below, to every test registered between these two snapshots.
    get_property(_tilefinch_tests_before_lab DIRECTORY PROPERTY TESTS)

    add_test(NAME tilefinch-output-test-exit-status-tests
        COMMAND ${CMAKE_COMMAND}
            -DTILEFINCH_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -DTILEFINCH_SCRATCH=${CMAKE_CURRENT_BINARY_DIR}/output-test-exit-status
            -DTILEFINCH_LAB=$<TARGET_FILE:psp-browser-lab>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_run_output_test.cmake)
    set_tests_properties(tilefinch-output-test-exit-status-tests PROPERTIES
        TIMEOUT 30)

    tilefinch_add_output_test(reader-profile-default-none
        COMMAND psp-browser-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/demo.html
            --no-render --limit-mb 24
        EXPECT "reader profile=none"
        TIMEOUT 30)

    tilefinch_add_output_test(reader-profile-explicit-opt-in
        COMMAND psp-browser-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/demo.html
            --reader-profile wikipedia --no-render --limit-mb 24
        EXPECT "reader profile=wikipedia"
        TIMEOUT 30)

    # The lab's realistic profile is the PSP app's own configuration
    # (BROWSER_PSP_APP_* shared with src/psp_boot_config.c).
    tilefinch_add_output_test(lab-psp-realistic-profile-matches-app
        COMMAND psp-browser-interactive-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/demo.html
            --psp-profile realistic
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/lab-psp-realistic-profile.ppm
        EXPECT "runtime-profile=realistic limit-mb=32 adaptive=yes history=4 session-cache=655360 tiles=24 navigation=transactional\nruntime-policy scripts=512 source-bytes=16777216 file-bytes=4194304 heap-bytes=5242880 stylesheets=64 css-bytes=3145728 css-file-bytes=786432"
        TIMEOUT 30)
    # The lab derives script limits through the app's own helper, so a
    # per-file limit above the total is clamped to the total here too.
    tilefinch_add_output_test(lab-script-file-limit-clamped-to-total
        COMMAND psp-browser-interactive-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/demo.html
            --psp-profile realistic
            --script-total-mb 1 --script-file-kb 2048
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/lab-script-file-limit.ppm
        EXPECT "runtime-policy scripts=[0-9]+ source-bytes=1048576 file-bytes=1048576 "
        TIMEOUT 30)

    # A top-level DataDome 403 (sanitized from a news-site capture) must
    # raise the bot-protection notice rather than a silent blank page.
    tilefinch_add_output_test(bot-wall-notice-datadome
        COMMAND psp-browser-interactive-lab
            --url https://www.nytimes.com/
            --replay-http-response-keyed
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/news-compat/bot-wall-datadome
            --psp-profile realistic --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/news-compat/bot-wall-datadome/commands
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/bot-wall-datadome-final.ppm
        EXPECT "bot-wall detected=yes site=\"nytimes.com\" vendor=\"DataDome\" status=403 blank-refused-script=no paints=content notice=\"nytimes.com blocked Tilefinch[|]Bot protection: this site may not work\""
        TIMEOUT 30)

    # A child frame's big script (over SCRIPT_HEAVY_UNIT_BYTES, as a bot
    # check's) waits for the page's frame answer instead of running
    # unasked; the frame then loads with it (run) or without it (stop).
    # The page's own answer stays open either way, and "top": after "Not
    # now" for the frame, the page's own later big script still loads. The
    # frame's Set-Cookie is taken once. Its earlier inline script runs once;
    # a late heavy script resumes in the same realm, so the first cookie
    # message remains the server value rather than the replayed value.
    foreach(answer IN ITEMS run stop top)
        set(_heavy_frame_reject "loop command-failed;interactive failure")
        if(answer STREQUAL "run")
            set(_heavy_frame_expect
                "heavy-frame-answer run ok=yes"
                "experimental-node id=\"result\" text=\"check-ran\"")
            list(APPEND _heavy_frame_reject "answered=run"
                "heavy-frames waiting=0/0 refused=1")
        elseif(answer STREQUAL "stop")
            set(_heavy_frame_expect
                "heavy-frame-answer stop ok=yes"
                "experimental-node id=\"result\" text=\"check-refused\""
                "heavy-frames waiting=0/0 refused=1 asks=no")
            list(APPEND _heavy_frame_reject "answered=refuse")
        else()
            set(_heavy_frame_expect
                "heavy-frame-answer stop ok=yes"
                "experimental-node id=\"result\" text=\"check-refused\""
                "experimental-node id=\"top\" text=\"top-big-loaded\""
                "heavy-page class=none script-bytes=270018 .* refused=0 .* answered=no")
            list(APPEND _heavy_frame_reject "top-big-refused" "answered=refuse")
        endif()
        tilefinch_add_output_test(heavy-frame-script-${answer}
            COMMAND psp-browser-interactive-lab
                --url https://wall.test/
                --replay-http-response-keyed
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/heavy-frame-check
                --psp-profile realistic --fetch-scripts --heavy-policy ask
                --commands ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/heavy-frame-check/commands-${answer}
                --no-loop-capture
                --output ${CMAKE_CURRENT_BINARY_DIR}/heavy-frame-${answer}.ppm
            EXPECT "heavy-page class=none script-bytes=0 .* waiting=0/0 .* answered=no"
                "heavy-frames waiting=1/270018 refused=0 asks=yes kept=1/350 url=\"https://wall.test/check/frame\""
                ${_heavy_frame_expect}
                "heavy-frames waiting=0/0 refused=[01] asks=no kept=0/0"
                "experimental-node id=\"cookie\" text=\"cookie:seen=server\""
            REJECT ${_heavy_frame_reject}
            TIMEOUT 30)
    endforeach()

    # Stopping the page's scripts retires its realms; the held frame's kept
    # response goes with them instead of staying until the next page.
    tilefinch_add_output_test(heavy-frame-script-retire
        COMMAND psp-browser-interactive-lab
            --url https://wall.test/
            --replay-http-response-keyed
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/heavy-frame-check
            --psp-profile realistic --fetch-scripts --heavy-policy ask
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/heavy-frame-check/commands-retire
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/heavy-frame-retire.ppm
        EXPECT "heavy-frames waiting=1/270018 refused=0 asks=yes kept=1/350"
            "stop-scripts ok=yes"
            "stop-scripts ok=yes.*heavy-frames waiting=0/0 refused=0 asks=no kept=0/0"
        REJECT "loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-script-order-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-scripts.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-lazy-scripts
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-lazy-script-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-script-reference.ppm
        EXPECT "experimental-node id=\"order-result\" text=\"head>alpha>beta>module:visibility=yes:relations=yes\""
        REJECT "loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-parser-raw-visibility-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-parser-raw.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-parser-raw
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-parser-raw-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-parser-raw-reference.ppm
        EXPECT "experimental-node id=\"raw-parser-result\" text=\"RAW-PARSER-PASS\""
        REJECT "RAW-PARSER-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-raw-relations-reference
        COMMAND psp-browser-interactive-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-raw-relations.html
            --psp-profile strict --ticks 2
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-raw-relation-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-raw-relations-reference.ppm
        EXPECT "experimental-node id=\"raw-result\" text=\"RAW-PASS\""
        REJECT "RAW-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-remote-geometry-reference
        COMMAND psp-browser-interactive-lab
            --fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-remote-geometry.html
            --psp-profile strict --ticks 2
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-remote-geometry-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-remote-geometry-reference.ppm
        EXPECT "experimental-node id=\"geometry-result\" text=\"GEOMETRY-PASS\""
        REJECT "GEOMETRY-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-query-order-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-query-order.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-query-order
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --ticks 2
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-query-order-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-query-order-reference.ppm
        EXPECT "experimental-node id=\"query-order-result\" text=\"ORDER-PASS\""
        REJECT "ORDER-FAIL;loop command-failed"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-wide-query-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-wide-query.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-wide-query
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-wide-query-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-wide-query-reference.ppm
        EXPECT "experimental-node id=\"wide-query-result\" text=\"WIDE-QUERY-PASS\""
        REJECT "WIDE-QUERY-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-root-mutation-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-root-mutation.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-root-mutation
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-root-mutation-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-root-mutation-reference.ppm
        EXPECT "experimental-node id=\"root-result\" text=\"ROOT-MUTATION-PASS\""
        REJECT "ROOT-MUTATION-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-root-attributes-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-root-attributes.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-root-attributes
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-root-attributes-reference-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-root-attributes-reference.ppm
        EXPECT "experimental-node-attribute id=\"root-html\" name=\"data-root-state\" value=\"html-kept\";experimental-node-attribute id=\"root-head\" name=\"data-root-state\" value=\"head-kept\";experimental-node-attribute id=\"root-body\" name=\"data-root-state\" value=\"body-kept\""
        REJECT "loop command-failed;interactive failure"
        TIMEOUT 30)

    tilefinch_add_output_test(full-document-root-text-reference
        COMMAND psp-browser-interactive-lab
            --url https://section-root-text.test/page
            --replay-http ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/http-section-root-text
            --deterministic-replay-seed 42
            --psp-profile strict --fetch-scripts
            --commands ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/section-root-text-commands.txt
            --no-loop-capture
            --output ${CMAKE_CURRENT_BINARY_DIR}/section-root-text-reference.ppm
        EXPECT "experimental-node id=\"root-text-result\" text=\"ROOT-TEXT-PASS\""
        REJECT "ROOT-TEXT-FAIL;loop command-failed;interactive failure"
        TIMEOUT 30)

    get_property(_tilefinch_lab_scenarios DIRECTORY PROPERTY TESTS)
    list(REMOVE_ITEM _tilefinch_lab_scenarios ${_tilefinch_tests_before_lab})
    set_tests_properties(${_tilefinch_lab_scenarios} PROPERTIES
        LABELS "tilefinch;lab;scenario")

    # Load-tolerant timeouts for CPU-bound tests. A TIMEOUT bounds a hang,
    # not speed, but the suite shares the host with other builds and test
    # runs: at load averages of 100-175 on a 10-core host, tests in a -j8
    # run took up to 6.4x their CPU time (10x for sub-second ones), and the
    # tightest of them timed out (ray queries: 3.3 s of CPU, 10 s limit).
    # Each test below therefore gets at least 20 times its CPU time,
    # rounded up to 10 s. A lower TIMEOUT at the registration site is
    # raised; a higher one stands. CPU is user+sys seconds of the whole
    # process tree in the release build, in tenths rounded up, the larger of
    # two runs of each enabled test's command under /usr/bin/time, one test
    # at a time; first measured 2026-10-06 at 9acecc62, re-measured at
    # e6e5c93e after the out-of-memory sweep in tilefinch-quickjs-oom-tests
    # (3.9 -> 6.6 s) and other later work. Tests already at 20x are absent.
    # Re-measure when a test's work grows.
    set(_tilefinch_test_cpu_tenths
        tilefinch-reference-capture-tests 61
        tilefinch-treadline-ray-query-tests 35
        tilefinch-game-video-analyzer-tests 248
        tilefinch-psp-game-stage-tests 21
        tilefinch-treadline-feature-budget-tests 168
        tilefinch-treadline-tiny-query-tests 19
        tilefinch-quickjs-oom-tests 66
        tilefinch-diagnostic-qr-tests 12
        tilefinch-treadline-partial-route-tests 33
        tilefinch-js-responsiveness-tests 40
        tilefinch-private-test-infrastructure-tests 29
        tilefinch-candidate-acceptance-runner-tests 8
        tilefinch-treadline-aim-guide-tests 109
        tilefinch-browser-engine-tests 30
        tilefinch-navigation-load-tests 30
        tilefinch-stylesheet-resource-tests 21
        tilefinch-reference-frame-tools-tests 9
        tilefinch-psp-sdk-contract-tests 38
        tilefinch-memory-pressure-tests 220
        tilefinch-memory-pressure-tests-nav-0 150
        tilefinch-memory-pressure-tests-nav-1 150
        tilefinch-memory-pressure-tests-nav-2 150
        tilefinch-memory-pressure-tests-nav-3 150
        tilefinch-memory-pressure-tests-dom 95
        tilefinch-private-interactive-tests 180
        tilefinch-fidelity-floor-tests 170
        tilefinch-psp-sdk-psplink-wrapper-tests 160
        tilefinch-swdec-bench-script-tests 130
        tilefinch-canvas-webgl-conformance-tests 120
        tilefinch-invalidation-verify-tests 100
        tilefinch-mutation-facts-tests 63
        tilefinch-embed-sdk-tests 100
        tilefinch-sdl-desktop-sdk-tests 60
        tilefinch-bootstrap-generator-refusal-tests 60)
    while(_tilefinch_test_cpu_tenths)
        list(POP_FRONT _tilefinch_test_cpu_tenths _test _tenths)
        if(NOT TEST ${_test})
            continue()
        endif()
        # 20x CPU in seconds is 2 * tenths; round up to a multiple of 10 s.
        math(EXPR _floor "((2 * ${_tenths} + 9) / 10) * 10")
        get_test_property(${_test} TIMEOUT _timeout)
        if(NOT _timeout OR _timeout LESS _floor)
            set_tests_properties(${_test} PROPERTIES TIMEOUT ${_floor})
        endif()
        set_tests_properties(${_test} PROPERTIES COST ${_tenths})
    endwhile()

    include(${CMAKE_CURRENT_LIST_DIR}/TilefinchPrivateTests.cmake)
    get_property(registered_test_binaries GLOBAL PROPERTY TILEFINCH_TEST_BINARIES)
    list(APPEND TILEFINCH_TEST_BINARY_TARGETS ${registered_test_binaries})
    list(REMOVE_DUPLICATES TILEFINCH_TEST_BINARY_TARGETS)
    add_custom_target(tilefinch-test-binaries
        DEPENDS ${TILEFINCH_TEST_BINARY_TARGETS}
                psp-browser-lab
                psp-browser-interactive-lab
                psp-browser-failure-recovery)
    if(TARGET tilefinch_bootstrap_bytecode_generator)
        add_dependencies(tilefinch-test-binaries
            tilefinch_bootstrap_bytecode_generator)
    endif()
endif()
