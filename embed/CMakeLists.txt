include(GNUInstallDirs)
add_library(tilefinch_embed SHARED view.c)
add_library(Tilefinch::Embed ALIAS tilefinch_embed)
target_include_directories(tilefinch_embed PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(tilefinch_embed PRIVATE tilefinch_core)
target_compile_features(tilefinch_embed PRIVATE c_std_11)
set_target_properties(tilefinch_embed PROPERTIES EXPORT_NAME Embed)
if(APPLE)
    set_target_properties(tilefinch_embed PROPERTIES INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(tilefinch_embed PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

if(PSP_BROWSER_BUILD_TESTS AND PSP_BROWSER_ENABLE_FETCH_TRACE)
    tilefinch_add_test_binary(tilefinch-embed-view-test test-view.c)
    target_link_libraries(tilefinch-embed-view-test PRIVATE Tilefinch::Embed tilefinch_core)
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
    foreach(case IN ITEMS distinct-document redirect-fragment draft-ownership)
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
        PATH_VARS CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR)
    # Install the private engine runtime, not its headers or link interface.
    install(TARGETS tilefinch_core
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT tilefinch-embed
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT tilefinch-embed)
    install(TARGETS tilefinch_embed
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT tilefinch-embed
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT tilefinch-embed
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT tilefinch-embed)
    install(FILES "${PROJECT_SOURCE_DIR}/include/tilefinch/embed.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/tilefinch" COMPONENT tilefinch-embed)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/TilefinchEmbedConfig.cmake" "${embed_location}"
        DESTINATION "${embed_package_dir}"
        COMPONENT tilefinch-embed)
    # A staged install must never write to intentionally absolute or
    # escaping destinations outside the test directory.
    set(embed_test_can_stage TRUE)
    foreach(dir IN ITEMS CMAKE_INSTALL_BINDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_INCLUDEDIR)
        if(IS_ABSOLUTE "${${dir}}" OR "${${dir}}" MATCHES "(^|/)[.][.](/|$)")
            set(embed_test_can_stage FALSE)
        endif()
    endforeach()
    if(PSP_BROWSER_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING AND embed_test_can_stage)
        add_test(NAME tilefinch-embed-sdk-tests
            COMMAND "${CMAKE_COMMAND}"
            "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
            "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/sdk-test"
            "-DSAMPLE_DIR=${PROJECT_SOURCE_DIR}/examples/embed-sdk"
            "-DTEST_FONT=${PROJECT_SOURCE_DIR}/fonts/DejaVuSans-Latin.ttf"
            "-DC_COMPILER=${CMAKE_C_COMPILER}" "-DINCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR}"
            "-DLIBDIR=${CMAKE_INSTALL_LIBDIR}" "-DCMAKE_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/test-install.cmake")
        set_tests_properties(tilefinch-embed-sdk-tests PROPERTIES
            LABELS "tilefinch;embedder" TIMEOUT 45)
        add_dependencies(tilefinch-test-binaries tilefinch_embed)
    endif()
endif()
