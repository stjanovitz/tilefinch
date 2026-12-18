include(GNUInstallDirs)
add_library(Tilefinch::Embed ALIAS tilefinch_embed)
# Expose the same headers in-tree and in a relocated SDK.
set(sdk_headers)
foreach(name IN LISTS TILEFINCH_API_HEADERS)
    set(header "${PROJECT_SOURCE_DIR}/include/tilefinch/${name}")
    list(APPEND sdk_headers "${header}")
    configure_file("${header}" "${CMAKE_CURRENT_BINARY_DIR}/include/tilefinch/${name}" COPYONLY)
endforeach()
target_include_directories(tilefinch_embed PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_features(tilefinch_embed PRIVATE c_std_11)
set_target_properties(tilefinch_embed PROPERTIES EXPORT_NAME Embed)
if(APPLE)
    set_target_properties(tilefinch_embed PROPERTIES INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(tilefinch_embed PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

if(PSP_BROWSER_BUILD_TESTS AND PSP_BROWSER_ENABLE_FETCH_TRACE)
    tilefinch_add_test_binary(tilefinch-embed-view-test test-view.c)
    # These white-box cases need engine internals. Do not export them from the SDK.
    target_sources(tilefinch-embed-view-test PRIVATE view.c)
    target_link_libraries(tilefinch-embed-view-test PRIVATE tilefinch_core)
    set(redirect_trace "${CMAKE_CURRENT_BINARY_DIR}/redirect-trace")
    set(redirect_page "<!doctype html><a href='#there'>Jump</a><p id=there>Here</p>")
    file(GENERATE OUTPUT "${redirect_trace}/trace.meta" CONTENT
        "psp-http-trace-clock=1\norigin-ms=1700000000000\ncapture-complete=yes\nrecord-count=5\n")
    function(tilefinch_embed_history_response trace index request effective body)
        string(LENGTH "${body}" length)
        file(GENERATE OUTPUT "${trace}/${index}.body" CONTENT "${body}")
        file(GENERATE OUTPUT "${trace}/${index}.meta" CONTENT
            "psp-http-trace=1\nmethod=GET\nurl=${request}\nsuccess=1\nstatus=200\nlength=${length}\neffective-url=${effective}\ncontent-type=text/html\nset-cookie-count=0\n")
    endfunction()
    tilefinch_embed_history_response("${redirect_trace}" 0000 "https://async-engine.test/redirect"
        "https://destination.test/page" "${redirect_page}")
    tilefinch_embed_history_response("${redirect_trace}" 0001 "https://destination.test/page#first"
        "https://destination.test/page" "<!doctype html><p id=first>First document</p>")
    tilefinch_embed_history_response("${redirect_trace}" 0002 "https://destination.test/page"
        "https://destination.test/page" "<!doctype html><p id=first>First document</p>")
    tilefinch_embed_history_response("${redirect_trace}" 0003 "https://fragment.test/page#old"
        "https://fragment.test/page#new" "${redirect_page}")
    tilefinch_embed_history_response("${redirect_trace}" 0004 "https://fragment.test/page"
        "https://fragment.test/page#new" "${redirect_page}")
    set(reload_trace "${CMAKE_CURRENT_BINARY_DIR}/redirect-reload-trace")
    file(GENERATE OUTPUT "${reload_trace}/trace.meta" CONTENT
        "psp-http-trace-clock=1\norigin-ms=1700000000000\ncapture-complete=yes\nrecord-count=1\n")
    tilefinch_embed_history_response("${reload_trace}" 0000 "https://async-engine.test/redirect"
        "https://async-engine.test/redirect" "<!doctype html><input name=draft value=Reloaded>")
    add_test(NAME tilefinch-embed-view-tests COMMAND tilefinch-embed-view-test
        "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async" "${redirect_trace}")
    set_tests_properties(tilefinch-embed-view-tests PROPERTIES
        LABELS "tilefinch;embedder" TIMEOUT 20)
    foreach(case IN ITEMS distinct-document redirect-fragment draft-ownership desktop shared-pressure permission controller-parity tab-parity)
        add_test(NAME tilefinch-embed-${case}-tests COMMAND tilefinch-embed-view-test
            "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async" "${redirect_trace}" "${case}")
        set_tests_properties(tilefinch-embed-${case}-tests PROPERTIES
            LABELS "tilefinch;embedder" TIMEOUT 20)
    endforeach()
    foreach(case IN ITEMS redirect-reload redirect-reload-sync)
        add_test(NAME tilefinch-embed-${case}-tests COMMAND tilefinch-embed-view-test
            "${reload_trace}" "${redirect_trace}" "${case}")
        set_tests_properties(tilefinch-embed-${case}-tests PROPERTIES
            LABELS "tilefinch;embedder" TIMEOUT 20)
    endforeach()
    add_dependencies(tilefinch-test-binaries tilefinch-embed-view-test)
endif()

# Keep the same notice tree beside every redistributed host runtime.
# Preserve subdirectories: e.g. multiple dependencies have a file called LICENSE.
function(tilefinch_embed_notices output)
    set(paths LICENSE THIRD_PARTY_NOTICES.md fonts/LICENSE-Unifont.txt
        third_party/public_suffix/README.md third_party/public_suffix/LICENSE.MPL-2.0
        third_party/public_suffix/LICENSE.chromium)
    foreach(item IN ITEMS lexbor/LICENSE lexbor/NOTICE quickjs/LICENSE
            libwebp/COPYING libwebp/PATENTS brotli/LICENSE sheenbidi/LICENSE
            freetype/FTL.TXT freetype/LICENSE.TXT freetype/NOTICE-embedded.txt
            nanosvg/LICENSE.txt stb/LICENSE simde/LICENSE wamr/LICENSE
            unicode/LICENSE whatwg/LICENSE
            curl/COPYING zlib/README)
        list(APPEND paths "third_party/notices/${item}")
    endforeach()
    set(${output} "${paths}" PARENT_SCOPE)
endfunction()

function(tilefinch_notice_directory output path)
    get_filename_component(dir "${path}" DIRECTORY)
    string(REGEX REPLACE "^third_party/(notices/)?" "" dir "${dir}")
    set(${output} "${dir}" PARENT_SCOPE)
endfunction()

# The adapter owns its private runtime dependencies, including for packages
# which ship the desktop executable without the SDK.
function(tilefinch_install_embed_runtime component)
    install(TARGETS tilefinch_embed
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT ${component}
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT ${component}
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT ${component})
    tilefinch_embed_notices(notices)
    foreach(path IN LISTS notices)
        tilefinch_notice_directory(dir "${path}")
        install(FILES "${PROJECT_SOURCE_DIR}/${path}"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/tilefinch/${dir}"
            COMPONENT ${component})
    endforeach()
endfunction()

if(TILEFINCH_BUILD_EMBED_API)
    include(CMakePackageConfigHelpers)
    set(embed_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/TilefinchEmbed")
    # Publish the actual filename for each installed configuration without
    # exporting the private runtime as another CMake target.
    set(embed_config "$<IF:$<BOOL:$<CONFIG>>,$<UPPER_CASE:$<CONFIG>>,NOCONFIG>")
    set(embed_location "${CMAKE_CURRENT_BINARY_DIR}/TilefinchEmbedLocation-${embed_config}.cmake")
    file(GENERATE OUTPUT "${embed_location}" CONTENT
        "set_property(TARGET Tilefinch::Embed APPEND PROPERTY IMPORTED_CONFIGURATIONS ${embed_config})\nset_and_check(_tilefinch_embed_library \"\${_tilefinch_embed_libdir}/$<TARGET_FILE_NAME:tilefinch_embed>\")\nset_property(TARGET Tilefinch::Embed PROPERTY IMPORTED_LOCATION_${embed_config} \"\${_tilefinch_embed_library}\")\n")
    configure_package_config_file(TilefinchEmbedConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/TilefinchEmbedConfig.cmake"
        INSTALL_DESTINATION "${embed_package_dir}"
        PATH_VARS CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_DATADIR)
    # Keep the original package discoverable for existing embedders.
    install(FILES TilefinchConfig.cmake
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Tilefinch" COMPONENT tilefinch-embed)
    tilefinch_install_embed_runtime(tilefinch-embed)
    if(TILEFINCH_LIBRARY_BRIDGE)
        install(FILES bridge.d.ts tilefinch-pack.py tilefinch-keyboard.js TilefinchApp.cmake
            tilefinch-bind.py device.js
            DESTINATION "${CMAKE_INSTALL_DATADIR}/tilefinch" COMPONENT tilefinch-embed)
        install(FILES preview/CMakeLists.txt preview/main.c
            DESTINATION "${CMAKE_INSTALL_DATADIR}/tilefinch/preview" COMPONENT tilefinch-embed)
        install(FILES preview/panel/app.files preview/panel/index.html preview/panel/panel.css
            preview/panel/panel.js preview/panel/data.json preview/panel/sun.svg
            DESTINATION "${CMAKE_INSTALL_DATADIR}/tilefinch/preview/panel" COMPONENT tilefinch-embed)
        if(TILEFINCH_LIBRARY_STREAMS)
            install(FILES streams.d.ts DESTINATION "${CMAKE_INSTALL_DATADIR}/tilefinch" COMPONENT tilefinch-embed)
        endif()
    endif()
    install(FILES ${sdk_headers}
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/tilefinch" COMPONENT tilefinch-embed)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/TilefinchEmbedConfig.cmake" "${embed_location}"
        DESTINATION "${embed_package_dir}"
        COMPONENT tilefinch-embed)
    # A staged install must never write to intentionally absolute or
    # escaping destinations outside the test directory.
    set(embed_test_can_stage TRUE)
    foreach(dir IN ITEMS CMAKE_INSTALL_BINDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_DATADIR)
        if(IS_ABSOLUTE "${${dir}}" OR "${${dir}}" MATCHES "(^|/)[.][.](/|$)")
            set(embed_test_can_stage FALSE)
        endif()
    endforeach()
    set(TILEFINCH_EMBED_CAN_STAGE "${embed_test_can_stage}" PARENT_SCOPE)
    # A cross SDK check must compile the external project for the same
    # target and run its binaries under the caller's emulator.
    if(embed_test_can_stage AND (NOT CMAKE_CROSSCOMPILING OR
            (TILEFINCH_LIBRARY_ONLY AND CMAKE_CROSSCOMPILING_EMULATOR)))
        set(sdk_check
            "-DTEST_BRIDGE=${TILEFINCH_LIBRARY_BRIDGE}"
            "-DTEST_STREAMS=${TILEFINCH_LIBRARY_STREAMS}"
            "-DTEST_DISPLAY=${TILEFINCH_LIBRARY_DISPLAY}"
            "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
            "-DSAMPLE_DIR=${PROJECT_SOURCE_DIR}/examples/embed-sdk" "-DDATADIR=${CMAKE_INSTALL_DATADIR}"
            "-DTEST_FONT=${PROJECT_SOURCE_DIR}/fonts/DejaVuSans-Latin.ttf"
            "-DC_COMPILER=${CMAKE_C_COMPILER}" "-DINCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}"
            "-DPOINTER_BYTES=${CMAKE_SIZEOF_VOID_P}"
            "-DLIBDIR=${CMAKE_INSTALL_LIBDIR}" "-DCMAKE_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/test-install.cmake")
        if(TILEFINCH_LIBRARY_ONLY)
            # No lab/test runtime in standalone builds. Test the stripped
            # installation using a separate out-of-tree consumer instead.
            add_custom_target(check-libtilefinch
                COMMAND "${CMAKE_COMMAND}" "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/sdk-check"
                    "-DSDK_CROSS=${CMAKE_CROSSCOMPILING}" "-DSDK_TOOLCHAIN=${CMAKE_TOOLCHAIN_FILE}"
                    "-DSDK_SYSTEM=${CMAKE_SYSTEM_NAME}" "-DSDK_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}"
                    "-DSDK_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
                    -DTEST_STRIP=ON ${sdk_check}
                DEPENDS tilefinch_embed VERBATIM)
        elseif(PSP_BROWSER_BUILD_TESTS)
            add_test(NAME tilefinch-embed-sdk-tests
                COMMAND "${CMAKE_COMMAND}" "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/sdk-test" ${sdk_check})
            set_tests_properties(tilefinch-embed-sdk-tests PROPERTIES
                LABELS "tilefinch;embedder" COST 100 PROCESSORS 2 TIMEOUT 45)
            add_dependencies(tilefinch-test-binaries tilefinch_embed)
        endif()
    endif()
endif()
