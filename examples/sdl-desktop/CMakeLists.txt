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
    set_tests_properties(tilefinch-sdl-desktop-home-tests
        tilefinch-sdl-desktop-blank-tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
        LABELS "tilefinch;desktop" TIMEOUT 10)
    add_test(NAME tilefinch-sdl-desktop-tests COMMAND tilefinch-desktop
        --fixture "${demo}" --smoke "${CMAKE_CURRENT_BINARY_DIR}/smoke.txt")
    set_tests_properties(tilefinch-sdl-desktop-tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
        LABELS "tilefinch;desktop" TIMEOUT 10)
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
    endif()
    add_dependencies(tilefinch-test-binaries tilefinch-desktop)
endif()
