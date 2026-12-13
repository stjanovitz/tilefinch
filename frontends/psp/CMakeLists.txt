# Installed with the local device SDK alongside Sources.cmake and src/.
cmake_minimum_required(VERSION 3.21)
project(tilefinch_psp_client LANGUAGES C)
if(NOT PSP)
    message(FATAL_ERROR "Configure with the PSPDEV toolchain")
endif()
find_package(Tilefinch CONFIG REQUIRED)
include(Sources.cmake)
add_executable(psp-browser-script ${frontend_sources})
target_include_directories(psp-browser-script PRIVATE src src/stt)
target_link_libraries(psp-browser-script PRIVATE Tilefinch::Tilefinch)
set_target_properties(psp-browser-script PROPERTIES C_STANDARD 11 C_EXTENSIONS OFF)
if(no_lto)
    set_source_files_properties(${no_lto} PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()
find_program(psp_objdump psp-objdump REQUIRED)
add_custom_command(TARGET psp-browser-script POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DPSP_OBJDUMP=${psp_objdump}
        -DPSP_ELF=$<TARGET_FILE:psp-browser-script> -DPSP_TEXT_LIMIT=${text_limit}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/CheckPspTextSize.cmake" VERBATIM)
create_pbp_file(TARGET psp-browser-script TITLE "Tilefinch"
                ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
