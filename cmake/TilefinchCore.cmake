# The application and its labs extend the reusable engine.
set(TILEFINCH_APPLICATION_SOURCES
    src/browser_services.c
    src/component_store.c
    src/page_captions.c
    src/danzeff_input.c
    src/glyph_component_store.c
    src/glyph_pack_offer.c
    src/install_paths.c
    src/offline_download.c
    src/zip_install.c
    src/offline_library.c
    src/psp_time_policy.c
    src/media_h264_psp_compat.c
    src/psp_media_state.c
    src/psp_network_supervisor.c
    src/canvas_ge_presenter.c
    src/ge_scratch.c
    src/session_persistence.c
    src/swdec_component_store.c
    src/update_manifest.c
    src/update_root_embedded.c
    src/update_client.c
    src/update_history.c
    src/update_journal.c
    src/update_installer.c
    src/update_package.c
    src/update_slot.c
    src/update_state.c
    src/update_storage.c
    src/voice_component.c
    src/youtube_playlist.c
    src/youtube_login.c
    src/youtube_lite.c
    src/youtube_lite_json.c
    src/youtube_lite_document.c
    src/youtube_lite_feed.c
    src/youtube_resolver.c
    src/youtube_adapter.c
    src/providers/application.c
    src/psp_network_diagnostics.c
    src/webvtt.c
    src/youtube_subtitles.c
)

# Portable browser engine core shared by both libtilefinch (tilefinch_embed)
# and the device/lab builds (tilefinch_core). Keep PSP/device-app backends
# and lab/test instrumentation in the separate lists below so libtilefinch
# stays opt-in by construction.
set(TILEFINCH_ENGINE_SOURCES
    src/browser_config.c
    src/browser_engine.c
    src/browser_engine/browser_engine_input.c
    src/browser_engine/browser_engine_navigation.c
    src/browser_engine/browser_engine_reader.c
    src/browser_engine/browser_engine_render.c
    src/browser_engine/browser_engine_report.c
    src/browser_turn.c
    src/browser_heavy_notice.c
    src/browser_profile.c
    src/browser_tabs.c
    src/browser_tab_flow.c
    src/budget.c
    src/cache_verify.c
    src/frame_lite.c
    src/frame_pumps.c
    src/preview_policy.c
    src/declarative_refresh.c
    src/bot_wall.c
    src/content_blocker.c
    src/content_security_policy.c
    src/controller.c
    src/media_discovery.c
    src/media_candidates.c
    src/media_failure_message.c
    src/json_scan.c
    src/linked_video_preview.c
    src/data_url.c
    src/diagnostics.c
    src/document.c
    src/document_adopted_sheets.c
    src/document_backing.c
    ${PSP_BROWSER_TRANSPORT_SOURCE}
    ${PSP_BROWSER_TRANSPORT_UNIT_SOURCES}
    src/frame_sandbox.c
    src/page_dialog.c
    src/media_capture.c
    src/clip_shape.c
    src/font.c
    src/game_audio.c
    src/game_audio_timeline.c
    src/gamepad.c
    src/image.c
    src/image_noscript.c
    src/image_decode.c
    src/image_retarget.c
    src/image_svg_decode.c
    src/generated/js_bootstrap_bytecode.c
    src/js_dom_bindings.c
    src/js_dom/js_dom_handles.c
    src/js_dom/js_dom_mutations.c
    src/js_game_audio.c
    src/js_media_capture.c
    src/js_canvas_bridge.c
    src/js_collation.c
    src/js_computed_style.c
    src/js_webgl_bridge.c
    src/js_wasm_bridge.c
    src/js_fetch_cors.c
    src/js_lazy_webpack.c
    src/script_text_lz.c
    src/js_source_store.c
    src/js_module_loader.c
    src/js_runtime.c
    src/js_runtime/js_runtime_bootstrap.c
    src/js_runtime/js_runtime_host.c
    src/js_runtime/js_runtime_data.c
    src/js_runtime/js_runtime_evaluation.c
    src/js_runtime/js_runtime_event_loop.c
    src/js_runtime/js_runtime_loop.c
    src/js_runtime/js_runtime_dispatch.c
    src/js_runtime/js_runtime_heap.c
    src/js_runtime/js_runtime_surface.c
    src/js_runtime/js_runtime_audio_slots.c
    src/layout.c
    src/layout_bidi.c
    src/media_mp3.c
    src/layout_block.c
    src/layout_block_decoration.c
    src/layout_block_flexrow.c
    src/layout_anchor.c
    src/layout_block_geometry.c
    src/layout_block_grid.c
    src/layout_block_margins.c
    src/layout_block_replaced.c
    src/layout_controls.c
    src/layout_float.c
    src/layout_flex.c
    src/layout_grid_placement.c
    src/layout_counters.c
    src/layout_inline.c
    src/layout_intrinsic.c
    src/layout_paint.c
    src/layout_replaced.c
    src/layout_reuse.c
    src/layout_text_cache.c
    src/layout_scroll.c
    src/layout_hit.c
    src/layout_table.c
    src/navigation.c
    src/navigation/navigation_background.c
    src/navigation/navigation_commit.c
    src/navigation/navigation_document_stream.c
    src/navigation/navigation_frames.c
    src/navigation/navigation_history.c
    src/navigation/navigation_load.c
    src/navigation/navigation_mutations.c
    src/navigation/navigation_pointer.c
    src/navigation/navigation_relayout.c
    src/navigation/navigation_style.c
    src/omnibox.c
    src/file_download.c
    src/page_find.c
    src/platform.c
    src/public_suffix.c
    src/render.c
    src/render/render_canvas.c
    src/render/render_overlays.c
    src/render/render_raster.c
    src/reader_mode.c
    src/feed_view.c
    src/request_context.c
    src/resource_integrity.c
    src/resources.c
    src/resources_fonts.c
    src/sha256.c
    src/web_crypto.c
    src/script_admission.c
    src/script_lazy.c
    src/script_loader.c
    src/session.c
    src/session_cookies.c
    src/session_lazy_bundle.c
    src/session_script_disk.c
    src/session_site_storage.c
    src/site_adapter.c
    src/selector_syntax.c
    src/site_identity.c
    src/style.c
    src/style_focus.c
    src/style_pointer.c
    src/style_compat_reveal.c
    src/style_radius.c
    src/style_has_invalidation.c
    src/style_match.c
    src/style_math.c
    src/style_properties.c
    src/style_queries.c
    src/style_resolve.c
    src/style_retained_matches.c
    src/style_scopes.c
    src/style_selector_program.c
    src/style_spans.c
    src/style_sheet.c
    src/style_sheet/animations.c
    src/style_sheet/style_sheet_invalidation.c
    src/style_sheet/style_sheet_parser.c
    src/style_sheet/style_sheet_rule_index.c
    src/style_sheet/style_sheet_rules.c
    src/style_sheet/style_sheet_variables.c
    src/style_values.c
    src/text_bidi.c
    src/text_encoding.c
    src/url.c
    src/viewport.c
    src/web_url.c
)

# Lab, census, and fault-injection instrumentation (never compiled into libtilefinch).
set(TILEFINCH_LAB_SOURCES
    src/tilefinch_test_faults.c
    src/fetch_fault.c
    src/work_vector.c
    src/work_ledger.c
    src/script_split.c
    src/script_census.c
)

# PSP / device-app backends with no public libtilefinch surface.
set(TILEFINCH_DEVICE_APP_SOURCES
    src/media_access.c
    src/browser_policy.c
    src/captive_portal.c
    src/fetch_websocket_frames.c
    src/media_capture_input.c
    src/glyph_component.c
    src/ui_language.c
    src/media_backend.c
    src/media_hls.c
    src/swdec/swdec_ts.c
    src/media_source.c
    src/media_http.c
    src/media_worker_request.c
    src/media_file.c
    src/media_mp4.c
    src/multiplayer.c
    src/multiplayer_protocol.c
    src/tls_session_store.c
    src/ca_bundle_validate.c
    src/web_app_manifest.c
)

set(TILEFINCH_CORE_SOURCES
    ${TILEFINCH_ENGINE_SOURCES}
    src/generated/js_bootstrap.c
    ${TILEFINCH_LAB_SOURCES}
    ${TILEFINCH_DEVICE_APP_SOURCES}
)
add_library(tilefinch_sheenbidi STATIC
    third_party/sheenbidi/Source/SheenBidi.c)
target_include_directories(tilefinch_sheenbidi PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sheenbidi/Headers"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sheenbidi/Source")
target_compile_definitions(tilefinch_sheenbidi PRIVATE
    SB_CONFIG_UNITY=1 SB_CONFIG_DISABLE_SCRATCH_MEMORY=1)

set(TILEFINCH_CENSUS_BOOTSTRAP_BYTECODE "" CACHE FILEPATH
    "Private generated bootstrap with line keys for attribution only")
if(TILEFINCH_CENSUS_BOOTSTRAP_BYTECODE)
    if(PSP AND NOT TILEFINCH_PSP_VALIDATION_LOG)
        message(FATAL_ERROR "Census bootstrap override is forbidden in shipping PSP builds")
    endif()
    list(REMOVE_ITEM TILEFINCH_CORE_SOURCES src/generated/js_bootstrap_bytecode.c)
    list(APPEND TILEFINCH_CORE_SOURCES "${TILEFINCH_CENSUS_BOOTSTRAP_BYTECODE}")
endif()

if(PSP)
    add_library(tilefinch_core STATIC ${TILEFINCH_CORE_SOURCES})
    # Native adapters and app services are supplied by the device application.
    # The two static archives have mutually recursive references; let CMake
    # repeat the archive group, not the implementation.
    add_library(tilefinch_application STATIC ${TILEFINCH_APPLICATION_SOURCES}
                src/youtube_device.c)
    target_link_libraries(tilefinch_application PRIVATE tilefinch_core)
    foreach(prop IN ITEMS COMPILE_OPTIONS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES)
        set_property(TARGET tilefinch_application APPEND PROPERTY ${prop}
            "$<TARGET_PROPERTY:tilefinch_core,${prop}>")
    endforeach()
    target_link_libraries(tilefinch_core INTERFACE tilefinch_application)
else()
    # Every host executable used to statically link this large archive.  One
    # engine edit consequently relinked the complete test fleet.  Host tools
    # are not shipped, so keep one shared engine image and let its consumers
    # retain their existing executable whenever only the implementation
    # changes.  The logical target dependency still guarantees the library is
    # rebuilt before a tool or test is run.
    if(TILEFINCH_LIBRARY_ONLY)
        # Reuse the core compile/link configuration without compiling a
        # second copy of the engine or bringing in application sources.
        add_library(tilefinch_core OBJECT EXCLUDE_FROM_ALL ${TILEFINCH_CORE_SOURCES})
    else()
        add_library(tilefinch_core SHARED ${TILEFINCH_CORE_SOURCES} ${TILEFINCH_APPLICATION_SOURCES})
    endif()
    set(CMAKE_LINK_DEPENDS_NO_SHARED ON)
    if(PSP_BROWSER_BUILD_TESTS)
        # The shipping copy of the bootstrap, under other names, for host
        # tests. Standalone desktop builds need only the ordinary copy.
        target_sources(tilefinch_core PRIVATE src/js_bootstrap_shipping_twin.c)
        # Host tests that inspect ScriptRuntime must see the same struct.
        target_compile_definitions(tilefinch_core PUBLIC
            JS_RT_BOOTSTRAP_SHIPPING_TWIN=1)
    endif()
endif()
# The PSP and its qualification labs select the application provider.
# The reusable library deliberately has no built-in video provider.
if(NOT TILEFINCH_LIBRARY_ONLY)
    target_compile_definitions(tilefinch_core PUBLIC TILEFINCH_APP_PROVIDER=1)
endif()
# Set capability defaults here, not in the renderer or script runtime. A
# small SDK build still has the full view API and may opt back into any
# individual capability. These are build defaults, not per-page quotas.
option(TILEFINCH_COMPACT "Default optional view capabilities to off" ${PSP})
if(TILEFINCH_COMPACT)
    set(view_default OFF)
else()
    set(view_default ON)
endif()
set(tilefinch_host_views ON)
if(PSP)
    set(tilefinch_host_views OFF)
endif()
# Only the host view adapter implements these input and event services.
# Keep unavailable options masked even in an existing device build tree.
include(CMakeDependentOption)
cmake_dependent_option(TILEFINCH_MULTITOUCH "Multi-contact input for opt-in views"
    ${view_default} "tilefinch_host_views" OFF)
cmake_dependent_option(TILEFINCH_DRAG_AND_DROP "In-document HTML pointer drag and drop"
    ${view_default} "tilefinch_host_views" OFF)
cmake_dependent_option(TILEFINCH_WINDOW_ACTIONS "New window notices and beforeunload requests"
    ${view_default} "tilefinch_host_views" OFF)
cmake_dependent_option(TILEFINCH_LOCAL_PAYLOADS "Script file pickers, generated downloads and blob audio"
    ${view_default} "tilefinch_host_views" OFF)
option(TILEFINCH_EXTENDED_CANVAS "Extra canvas sampling and vector fast paths" ${view_default})
option(TILEFINCH_LARGE_IMAGE_PRELOADS "Larger detached image working set on high budgets" ${view_default})
set(tilefinch_bootstrap_features TILEFINCH_MULTITOUCH TILEFINCH_DRAG_AND_DROP
    TILEFINCH_WINDOW_ACTIONS TILEFINCH_LOCAL_PAYLOADS)
foreach(feature IN ITEMS ${tilefinch_bootstrap_features} TILEFINCH_EXTENDED_CANVAS TILEFINCH_LARGE_IMAGE_PRELOADS)
    if(${feature})
        target_compile_definitions(tilefinch_core PUBLIC ${feature}=1)
    endif()
endforeach()
if(tilefinch_host_views)
    # The SDK and host labs support multiple views and resizable viewports.
    target_compile_definitions(tilefinch_core PUBLIC TILEFINCH_HOST_VIEWS=1)
endif()
if(NOT PSP OR TILEFINCH_PSP_VALIDATION_LOG)
    target_compile_definitions(tilefinch_core PUBLIC TILEFINCH_CANVAS_METRICS=1)
endif()
option(TILEFINCH_BUDGET_CALLSITE_TRACE
    "Log injected Budget refusal callsites in a disposable host build" OFF)
if(TILEFINCH_BUDGET_CALLSITE_TRACE)
    if(PSP)
        message(FATAL_ERROR
            "TILEFINCH_BUDGET_CALLSITE_TRACE is host-only")
    endif()
    target_compile_definitions(tilefinch_core PUBLIC
        TILEFINCH_BUDGET_CALLSITE_TRACE=1)
endif()
target_include_directories(tilefinch_core PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Interface translations are published beside the signed glyph packs.
set_property(SOURCE src/ui_language.c APPEND PROPERTY COMPILE_DEFINITIONS
    TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER="${TILEFINCH_GLYPH_COMPONENT_REPOSITORY_OWNER}"
    TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME="${TILEFINCH_GLYPH_COMPONENT_REPOSITORY_NAME}")
if(PSP)
    enable_language(ASM)
    target_sources(tilefinch_core PRIVATE
        src/media_backend_psp.c
        src/media_backend_psp_swdec.c)
    add_library(tilefinch_psp_media_imports STATIC
        src/media_backend_psp_imports.S)
    # Project-authored SystemCtrlForUser stubs replace the GPL-3.0
    # psp-cfw-sdk archive; see THIRD_PARTY_NOTICES.md.
    add_library(tilefinch_psp_systemctrl_imports STATIC
        src/systemctrl_user_imports.S)
    target_link_libraries(tilefinch_core PUBLIC
        tilefinch_psp_media_imports tilefinch_psp_systemctrl_imports
        pspaudiocodec pspaudio psputility pspgum)
endif()

if(PSP)
    find_program(TILEFINCH_PSP_OBJDUMP psp-objdump
        HINTS "$ENV{PSPDEV}/bin"
        REQUIRED)
endif()
if(PSP OR CMAKE_CROSSCOMPILING)
    # The generator links the target's QuickJS and cannot be assumed to
    # run on the build host. Check the complete committed manifest here;
    # native builds still compile and run the generator to verify bytecode.
    add_custom_target(check_tilefinch_bootstrap_generated
        COMMAND ${CMAKE_COMMAND}
            -DTILEFINCH_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -DTILEFINCH_BOOTSTRAP_MANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/generated.sha256
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/VerifyBootstrapManifest.cmake"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/generated.sha256"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap_bytecode.c"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Checking cross-build bootstrap source/artifact manifest")
    add_dependencies(tilefinch_core check_tilefinch_bootstrap_generated)
else()
    set(TILEFINCH_BOOTSTRAP_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap")
    file(GLOB TILEFINCH_BOOTSTRAP_INPUTS CONFIGURE_DEPENDS
        "${TILEFINCH_BOOTSTRAP_SOURCE_DIR}/*.js")
    list(APPEND TILEFINCH_BOOTSTRAP_INPUTS
        "${TILEFINCH_BOOTSTRAP_SOURCE_DIR}/sources.def")
    if(NOT TARGET tilefinch_brotli_decode)
        include(cmake/brotli_vendored.cmake)
    endif()
    add_executable(tilefinch_bootstrap_bytecode_generator
        tools/bootstrap_bytecode_generator.c)
    target_include_directories(tilefinch_bootstrap_bytecode_generator PRIVATE
        include internal/include src)
    target_link_libraries(tilefinch_bootstrap_bytecode_generator PRIVATE
        qjs tilefinch_brotli_test_encode)
    add_custom_target(regenerate_tilefinch_bootstrap
        COMMAND tilefinch_bootstrap_bytecode_generator
            "${TILEFINCH_BOOTSTRAP_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/js_bootstrap_bytecode.c"
        COMMAND ${CMAKE_COMMAND}
            -DTILEFINCH_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -DTILEFINCH_BOOTSTRAP_MANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/generated.sha256
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WriteBootstrapManifest.cmake"
        DEPENDS tilefinch_bootstrap_bytecode_generator ${TILEFINCH_BOOTSTRAP_INPUTS}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Regenerating embedded browser bootstrap sources and bytecode")
    add_custom_target(check_tilefinch_bootstrap_generated
        COMMAND ${CMAKE_COMMAND}
            -DTILEFINCH_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
            -DTILEFINCH_BOOTSTRAP_MANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/generated.sha256
            -DTILEFINCH_BOOTSTRAP_GENERATOR=$<TARGET_FILE:tilefinch_bootstrap_bytecode_generator>
            -DTILEFINCH_BOOTSTRAP_SCRATCH=${CMAKE_CURRENT_BINARY_DIR}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckBootstrapGenerated.cmake"
        DEPENDS tilefinch_bootstrap_bytecode_generator
            ${TILEFINCH_BOOTSTRAP_INPUTS}
            "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/generated.sha256"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Checking embedded browser bootstrap generated files")
    add_dependencies(tilefinch_core check_tilefinch_bootstrap_generated)
endif()

target_include_directories(tilefinch_core PUBLIC include internal/include PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sheenbidi/Source"
    "${stb_SOURCE_DIR}" "${nanosvg_SOURCE_DIR}/src"
    "${libwebp_SOURCE_DIR}/src")
if(NOT TARGET tilefinch_brotli_decode)
    include(cmake/brotli_vendored.cmake)
endif()
target_link_libraries(tilefinch_core PUBLIC webpdecoder tilefinch_sheenbidi)
if(NOT TARGET freetype)
    target_link_libraries(tilefinch_core PUBLIC tilefinch_brotli_decode)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The C11 build uses POSIX interfaces such as strnlen and clock_gettime.
    # glibc otherwise hides them in strict ISO C mode.
    target_compile_definitions(tilefinch_core PRIVATE _DEFAULT_SOURCE)
endif()
if(PSP)
    target_link_libraries(tilefinch_core PUBLIC ${TILEFINCH_PSP_ZLIB_LIBRARY})
else()
    find_package(ZLIB REQUIRED)
    target_link_libraries(tilefinch_core PUBLIC ZLIB::ZLIB)
endif()
if(DEFINED TILEFINCH_QUICKJS_ENGINE_ID)
    target_compile_definitions(tilefinch_core PRIVATE
        TILEFINCH_QUICKJS_ENGINE_ID="${TILEFINCH_QUICKJS_ENGINE_ID}")
endif()
if(TARGET tilefinch_wamr)
    target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_HAVE_WAMR=1)
    target_link_libraries(tilefinch_core PRIVATE tilefinch_wamr)
elseif(TARGET tilefinch-wasm-component)
    target_compile_definitions(
        tilefinch_core PRIVATE TILEFINCH_HAVE_WAMR_COMPONENT=1)
    target_include_directories(tilefinch_core PRIVATE
        "${TILEFINCH_WAMR_SOURCE_DIR}/core/iwasm/include")
endif()
if(NOT PSP_BROWSER_ENABLE_GIF)
    # Consumers need the same advertised image capability set as tilefinch_core;
    # tests and frontends must not assume GIF appears in Accept when its
    # decoder was compiled out.
    target_compile_definitions(tilefinch_core PUBLIC TILEFINCH_DISABLE_GIF=1)
endif()
if(PSP_BROWSER_DISABLE_TRACE)
    target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_NO_TRACE=1)
endif()
if(NOT PSP_BROWSER_ENABLE_FETCH_TRACE)
    target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_NO_FETCH_TRACE=1)
endif()
if(TILEFINCH_OWNER_CHECKS)
    # PUBLIC: the check adds owner fields to Budget, so every consumer must
    # agree on the structure layout.
    target_compile_definitions(tilefinch_core PUBLIC TILEFINCH_OWNER_CHECKS=1)
    if(NOT PSP)
        # The host check identifies threads through pthreads. Declare it with
        # the option: macOS folds these symbols into its system library, but
        # other hosts require explicit linkage. PUBLIC because budget.h then
        # includes <pthread.h> for every consumer.
        set(THREADS_PREFER_PTHREAD_FLAG ON)
        find_package(Threads REQUIRED)
        target_link_libraries(tilefinch_core PUBLIC Threads::Threads)
    endif()
endif()
if(TILEFINCH_PROFILE_LAYOUT_FLOW)
    if(NOT PSP OR NOT TILEFINCH_PSP_VALIDATION_LOG)
        message(FATAL_ERROR "Layout flow profiling requires PSP validation logging")
    endif()
    target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_PROFILE_LAYOUT_FLOW=1)
endif()
if(PSP AND TILEFINCH_PSP_VALIDATION_LOG)
    # Device-library diagnostics must use the same explicit opt-in as the
    # frontend log sink. Ordinary release builds compile both the formatter
    # and its argument evaluation away.
    target_compile_definitions(
        tilefinch_core PRIVATE TILEFINCH_PSP_VALIDATION_LOG=1)
    # Probe bodies (src/tf_probe.h): the formatting and arithmetic of the
    # core's validation reports. No other build compiles these units.
    target_sources(tilefinch_core PRIVATE
        src/browser_engine/browser_engine_probes.c
        src/image_probes.c
        src/js_runtime/js_runtime_probes.c
        src/layout_probes.c
        src/navigation/navigation_probes.c)
    # The fetch probes report on the libcurl transport and read its curl
    # types: a build with another transport has neither.
    if(PSP_BROWSER_LIBCURL_TRANSPORT)
        target_sources(tilefinch_core PRIVATE src/fetch/fetch_probes.c)
    endif()
endif()
if(PSP AND TILEFINCH_PSP_VALIDATION_LOG
       AND TILEFINCH_PSP_MEDIA_PICTURE_TRACE)
    target_compile_definitions(
        tilefinch_core PRIVATE TILEFINCH_PSP_MEDIA_PICTURE_TRACE=1)
endif()
if(NOT PSP_BROWSER_EMBED_BOOTSTRAP_SOURCE_FALLBACK)
    target_compile_definitions(
        tilefinch_core PRIVATE TILEFINCH_BOOTSTRAP_BYTECODE_ONLY=1)
endif()
if(PSP_BROWSER_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT tilefinch_ipo_supported OUTPUT tilefinch_ipo_error)
    if(tilefinch_ipo_supported)
        set_property(TARGET tilefinch_core PROPERTY
                     INTERPROCEDURAL_OPTIMIZATION TRUE)
    else()
        message(WARNING "LTO requested but unsupported: ${tilefinch_ipo_error}")
    endif()
endif()
if(PSP_BROWSER_CURL_IMPERSONATE_LIBRARY AND NOT PSP_BROWSER_LIBCURL_TRANSPORT)
    message(FATAL_ERROR
        "curl impersonation requires the bundled libcurl transport backend")
elseif(PSP_BROWSER_CURL_IMPERSONATE_LIBRARY)
    target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs
        "${PSP_BROWSER_CURL_IMPERSONATE_LIBRARY}")
    target_compile_definitions(tilefinch_core PRIVATE
        TILEFINCH_CURL_IMPERSONATE=1
        TILEFINCH_CURL_IMPERSONATE_TARGET="${PSP_BROWSER_CURL_IMPERSONATE_TARGET}")
elseif(PSP_BROWSER_LIBCURL_TRANSPORT)
    if(PSP AND PSP_BROWSER_CURL_STUB)
        # Hermetic replay never issues a transfer, so a no-op stub TU can
        # satisfy fetch.c's curl references and drop the SDK's static
        # libcurl + mbedtls + zlib (~1MB of text the 64MB device keeps).
        target_sources(tilefinch_core PRIVATE src/fetch_curl_stub.c)
        target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs)
    elseif(PSP)
        if(NOT EXISTS "${PSP_BROWSER_PSP_CA_BUNDLE}")
            message(FATAL_ERROR
                "Real PSP networking requires PSP_BROWSER_PSP_CA_BUNDLE: ${PSP_BROWSER_PSP_CA_BUNDLE}")
        endif()
        target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs
            ${TILEFINCH_PSP_TRANSPORT_LIBRARIES})
    elseif(TILEFINCH_LIBRARY_ONLY AND NOT TILEFINCH_LIBRARY_CURL)
        target_include_directories(tilefinch_core PRIVATE "${TILEFINCH_CURL_HEADERS}")
        target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs)
    else()
        target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs
            CURL::libcurl)
    endif()
else()
    target_link_libraries(tilefinch_core PUBLIC lexbor_static qjs)
endif()
if(PSP)
    target_sources(tilefinch_core PRIVATE src/update_crypto_mbedtls.c)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_sources(tilefinch_core PRIVATE src/update_crypto_openssl.c)
    target_link_libraries(tilefinch_core PUBLIC OpenSSL::Crypto)
endif()
if(PSP_BROWSER_FREETYPE_AVAILABLE)
    target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_HAVE_FREETYPE=1)
    if(TARGET Freetype::Freetype)
        target_link_libraries(tilefinch_core PUBLIC Freetype::Freetype)
    elseif(TARGET freetype)
        target_link_libraries(tilefinch_core PUBLIC freetype)
        target_compile_definitions(tilefinch_core PRIVATE TILEFINCH_HAVE_BOUNDED_WOFF2=1)
    else()
        target_include_directories(tilefinch_core PRIVATE ${FREETYPE_INCLUDE_DIRS})
        target_link_libraries(tilefinch_core PUBLIC ${FREETYPE_LIBRARIES})
    endif()
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(tilefinch_core PRIVATE -Wall -Wextra -Wpedantic -Werror=implicit-function-declaration)
    set_property(SOURCE src/generated/js_bootstrap.c
        src/js_bootstrap_shipping_twin.c APPEND PROPERTY
        COMPILE_OPTIONS -Wno-overlength-strings)
    # The YouTube sources compose error text from provider and transport
    # strings; only a literal may be a format string there.
    set_property(SOURCE src/youtube_lite.c src/youtube_lite_json.c
        src/youtube_lite_document.c src/youtube_lite_feed.c
        src/youtube_resolver.c src/youtube_playlist.c APPEND PROPERTY
        COMPILE_OPTIONS -Werror=format-security -Werror=format-nonliteral)
endif()
