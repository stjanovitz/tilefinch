find_package(SDL3 3.2 CONFIG REQUIRED)

set(demo "${CMAKE_CURRENT_SOURCE_DIR}/../core-embedder/demo.html")
set(fonts)
foreach(face SANS SERIF SANS_ITALIC SANS_BOLD SERIF_BOLD METRIC_SANS METRIC_SANS_BOLD)
    set(font "${PSP_BROWSER_${face}_FONT}")
    get_filename_component(name "${font}" NAME)
    list(APPEND fonts "${font}")
    list(APPEND font_names "DESKTOP_${face}=\"${name}\"")
endforeach()
list(APPEND fonts "${PROJECT_SOURCE_DIR}/fonts/LICENSE-DejaVu.txt"
                  "${PROJECT_SOURCE_DIR}/fonts/LICENSE-TilefinchSans.txt")
add_executable(tilefinch-desktop MACOSX_BUNDLE main.c)
target_link_libraries(tilefinch-desktop PRIVATE tilefinch_core SDL3::SDL3)
target_compile_definitions(tilefinch-desktop PRIVATE ${font_names})
set_target_properties(tilefinch-desktop PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "Tilefinch Desktop"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.tilefinch.desktop.prototype")
if(APPLE)
    target_sources(tilefinch-desktop PRIVATE "${demo}" ${fonts})
    set_source_files_properties("${demo}" PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
    set_source_files_properties(${fonts} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/fonts)
else()
    add_custom_command(TARGET tilefinch-desktop POST_BUILD COMMAND "${CMAKE_COMMAND}"
        -E copy_if_different "${demo}" "$<TARGET_FILE_DIR:tilefinch-desktop>/demo.html")
    add_custom_command(TARGET tilefinch-desktop POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:tilefinch-desktop>/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${fonts}
                "$<TARGET_FILE_DIR:tilefinch-desktop>/fonts" VERBATIM)
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tilefinch-desktop PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(PSP_BROWSER_BUILD_TESTS)
    add_test(NAME tilefinch-sdl-desktop-home-tests COMMAND tilefinch-desktop
        --smoke "${CMAKE_CURRENT_BINARY_DIR}/home-smoke.txt")
    add_test(NAME tilefinch-sdl-desktop-blank-tests COMMAND tilefinch-desktop
        --no-home --smoke "${CMAKE_CURRENT_BINARY_DIR}/blank-smoke.txt")
    add_test(NAME tilefinch-sdl-desktop-high-memory-tests COMMAND tilefinch-desktop
        --memory-mib 512 --fixture "${demo}" --smoke "${CMAKE_CURRENT_BINARY_DIR}/high-memory-smoke.txt")
    set_tests_properties(tilefinch-sdl-desktop-home-tests
        tilefinch-sdl-desktop-blank-tests tilefinch-sdl-desktop-high-memory-tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
        LABELS "tilefinch;desktop" TIMEOUT 10)
    add_test(NAME tilefinch-sdl-desktop-tests COMMAND tilefinch-desktop
        --fixture "${demo}" --smoke "${CMAKE_CURRENT_BINARY_DIR}/smoke.txt")
    set_tests_properties(tilefinch-sdl-desktop-tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
        LABELS "tilefinch;desktop" TIMEOUT 10)
    add_test(NAME tilefinch-sdl-desktop-invalid-memory-tests COMMAND tilefinch-desktop
        --memory-mib 513 --smoke "${CMAKE_CURRENT_BINARY_DIR}/invalid-memory-smoke.txt")
    set_tests_properties(tilefinch-sdl-desktop-invalid-memory-tests PROPERTIES
        WILL_FAIL TRUE LABELS "tilefinch;desktop" TIMEOUT 10
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software")
    if(PSP_BROWSER_ENABLE_FETCH_TRACE)
        add_test(NAME tilefinch-sdl-desktop-home-history-tests COMMAND tilefinch-desktop
            --smoke "${CMAKE_CURRENT_BINARY_DIR}/home-history-smoke.txt"
            --trace "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async")
        add_test(NAME tilefinch-sdl-desktop-history-tests COMMAND tilefinch-desktop
            --fixture "${demo}" --smoke "${CMAKE_CURRENT_BINARY_DIR}/history-smoke.txt"
            --trace "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async")
        set_tests_properties(tilefinch-sdl-desktop-history-tests
            tilefinch-sdl-desktop-home-history-tests PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
            LABELS "tilefinch;desktop" TIMEOUT 10)

        # Exercise the unmodified default desktop configuration over the
        # actual request path. The old 512 KiB cap silently skipped this
        # bundle; only successful execution paints the green status pixel.
        set(bundle_trace "${CMAKE_CURRENT_BINARY_DIR}/bundle-trace")
        set(bundle_page "<!doctype html><title>Bundle probe</title><div id='probe' style='background:#f00;width:64px;height:64px'></div><script src='/app.js'></script>")
        string(REPEAT "x" 540672 bundle_padding)
        set(bundle_script "/*${bundle_padding}*/document.getElementById('probe').style.backgroundColor='#00ff00';")
        file(GENERATE OUTPUT "${bundle_trace}/trace.meta" CONTENT
            "psp-http-trace-clock=1\norigin-ms=1700000000000\ncapture-complete=yes\nrecord-count=2\n")
        foreach(index IN ITEMS 0000 0001)
            if(index STREQUAL "0000")
                set(endpoint page)
                set(mime "text/html")
                set(body "${bundle_page}")
                set(version 1)
                set(extra "")
            else()
                set(endpoint app.js)
                set(mime "text/javascript")
                set(body "${bundle_script}")
                # Typed subresources require a verified security snapshot.
                # The FNV-1a digest covers bundle_script exactly.
                set(version 10)
                string(CONCAT extra
                    "cookie-values=redacted\nlogical-request-url=https://async-engine.test/app.js\n"
                    "async-delay-pumps=0\nexternal-cancel=0\ntransport-timeout=0\nredirect-origin-tainted=0\nerror=\n"
                    "request-body-length=0\nrequest-body-hash=cbf29ce484222325\nrequest-content-type=\n"
                    "request-cookie-bytes=0\nrequest-has-cf-clearance=0\nrequest-extra-header-bytes=0\nrequest-extra-header-shape=\n"
                    "request-allow-http-errors=1\nrequest-enforce-cors=0\nrequest-redirect-same-origin-only=0\n"
                    "request-cors-cached-response-validated=0\nrequest-if-none-match=\nrequest-if-modified-since=\n"
                    "request-referer=\nrequest-origin=\nrequest-accept=\nrequest-sec-fetch-dest=\nrequest-sec-fetch-mode=\nrequest-sec-fetch-site=\n"
                    "request-send-client-hints=0\nrequest-client-hint-tokens=\nrequest-client-hint-origin=\n"
                    "request-send-low-client-hints=1\nrequest-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
                    "request-user-agent=\nrequest-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
                    "request-credential-origin=\nrequest-initiator-url=\nrequest-referrer-source=\nrequest-referrer-policy=\n"
                    "response-body-hash=4bdb8c692de53b62\netag=\nlast-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\nserver=fixture\ncf-ray=\n"
                    "response-referrer-policy-metadata-valid=1\nresponse-referrer-policy-present=0\nresponse-referrer-policy=\n"
                    "response-security-headers-truncated=0\nresponse-header-count=1\nresponse-header-0=content-type: text/javascript\n")
            endif()
            string(LENGTH "${body}" body_length)
            file(GENERATE OUTPUT "${bundle_trace}/${index}.body" CONTENT "${body}")
            file(GENERATE OUTPUT "${bundle_trace}/${index}.meta" CONTENT
                "psp-http-trace=${version}\nmethod=GET\nurl=https://async-engine.test/${endpoint}\nsuccess=1\nstatus=200\nlength=${body_length}\neffective-url=https://async-engine.test/${endpoint}\ncontent-type=${mime}\nset-cookie-count=0\n${extra}")
        endforeach()
        add_test(NAME tilefinch-sdl-desktop-bundle-tests COMMAND tilefinch-desktop
            --smoke "${CMAKE_CURRENT_BINARY_DIR}/bundle-smoke.txt" --trace "${bundle_trace}" --expect-bundle)
        # The normal history trace reaches the same URL but lacks the probe.
        add_test(NAME tilefinch-sdl-desktop-wrong-bundle-tests COMMAND tilefinch-desktop
            --smoke "${CMAKE_CURRENT_BINARY_DIR}/wrong-bundle-smoke.txt"
            --trace "${PROJECT_SOURCE_DIR}/tests/fixtures/http-browser-engine-async" --expect-bundle)
        set_tests_properties(tilefinch-sdl-desktop-wrong-bundle-tests PROPERTIES WILL_FAIL TRUE)
        set_tests_properties(tilefinch-sdl-desktop-bundle-tests tilefinch-sdl-desktop-wrong-bundle-tests PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
            LABELS "tilefinch;desktop" TIMEOUT 10)
    endif()
    add_dependencies(tilefinch-test-binaries tilefinch-desktop)
endif()
