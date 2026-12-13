# Standalone consumer for the relocated SDK test. No engine checkout.
cmake_minimum_required(VERSION 3.21)
project(tilefinch_desktop_sdk LANGUAGES C)
find_package(TilefinchEmbed CONFIG REQUIRED)
find_package(SDL3 3.2 CONFIG REQUIRED)
add_executable(desktop main.c)
target_compile_definitions(desktop PRIVATE ${FONT_NAMES})
target_link_libraries(desktop PRIVATE Tilefinch::Embed SDL3::SDL3)
add_custom_command(TARGET desktop POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/fonts"
        "$<TARGET_FILE_DIR:desktop>/fonts" VERBATIM)
enable_testing()
add_test(NAME home COMMAND desktop --smoke home.txt)
add_test(NAME fixture COMMAND desktop --fixture "${CMAKE_CURRENT_SOURCE_DIR}/demo.html"
    --smoke fixture.txt)
set_tests_properties(home fixture PROPERTIES
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 10)
