cmake_minimum_required(VERSION 3.21)
project(tilefinch_embed_demo LANGUAGES C)

find_package(TilefinchEmbed CONFIG REQUIRED)
add_executable(tilefinch-embed-demo main.c)
target_link_libraries(tilefinch-embed-demo PRIVATE Tilefinch::Embed)
set_target_properties(tilefinch-embed-demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

enable_testing()
add_test(NAME tilefinch-embed-demo COMMAND tilefinch-embed-demo)
if(TILEFINCH_EMBED_TEST_FONT)
    add_executable(tilefinch-embed-local-font-test test-font.c)
    target_link_libraries(tilefinch-embed-local-font-test PRIVATE Tilefinch::Embed)
    add_test(NAME tilefinch-embed-local-font COMMAND tilefinch-embed-local-font-test
        "${TILEFINCH_EMBED_TEST_FONT}" "${CMAKE_CURRENT_BINARY_DIR}/missing/font.ttf")
endif()
