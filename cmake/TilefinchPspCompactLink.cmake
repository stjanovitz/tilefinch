# Keep the PSP browser's size profile reproducible in the standard build.
# Host builds, QuickJS (including its PGO flags), transport archives and
# separately loadable decoder/Wasm/voice components keep their own settings.
if(NOT PSP OR NOT PSP_BROWSER_COMPACT_LINK)
    return()
endif()

include(CheckIPOSupported)
check_ipo_supported(
    RESULT _tilefinch_compact_ipo OUTPUT _tilefinch_compact_ipo_error
    LANGUAGES C)
if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT _tilefinch_compact_ipo)
    message(FATAL_ERROR
        "The PSP compact link needs GCC's LTO toolchain: ${_tilefinch_compact_ipo_error}")
endif()

foreach(_tilefinch_compact_library IN ITEMS
        tilefinch_core tilefinch_application tilefinch_device_view tilefinch_psp_ui tilefinch_psp_display
        tilefinch_psp_media_scale tilefinch_psp_media_present
        tilefinch_psp_app_support tilefinch_diagnostic_qr
        tilefinch_boot_handoff tilefinch_voice_frontend
        lexbor_static freetype tilefinch_brotli_decode
        tilefinch_sheenbidi nanosvg nanosvgrast
        webpdecode webputilsdecode webpdecoder)
    if(TARGET ${_tilefinch_compact_library})
        # Also selects GCC-aware ar/ranlib for archives containing LTO objects.
        set_property(TARGET ${_tilefinch_compact_library} PROPERTY
            INTERPROCEDURAL_OPTIMIZATION TRUE)
        target_compile_options(${_tilefinch_compact_library} PRIVATE
            "$<$<COMPILE_LANGUAGE:C>:-flto;-fno-fat-lto-objects>")
    endif()
endforeach()

foreach(_tilefinch_compact_library IN ITEMS
        lexbor_static freetype tilefinch_brotli_decode
        tilefinch_sheenbidi nanosvg nanosvgrast
        webpdecode webputilsdecode webpdecoder)
    if(TARGET ${_tilefinch_compact_library})
        target_compile_options(${_tilefinch_compact_library} PRIVATE
            "$<$<COMPILE_LANGUAGE:C>:-Oz;-fno-tree-sra;-fno-ipa-sra>")
    endif()
endforeach()

if(TARGET psp-browser-script)
    # Its object files are also inputs to the relocatable browser. The same
    # GCC driver links both executables and loads the archive's LTO plugin.
    target_compile_options(psp-browser-script PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:-flto;-fno-fat-lto-objects>")
    target_link_options(psp-browser-script PRIVATE -flto=1 -flto-partition=one -fipa-icf)
endif()
if(TARGET psp-browser-script-dev-prx)
    target_link_options(psp-browser-script-dev-prx PRIVATE -flto=1 -flto-partition=one -fipa-icf)
endif()

# Keep the render loop, recursive layouts and existing image decoder at
# their established codegen/stack settings, including with the compact link.
set_property(SOURCE src/psp_script_main.c src/layout_block.c
    src/layout_block_grid.c src/image_decode.c
    APPEND PROPERTY COMPILE_OPTIONS -fno-lto)

# The ABI gate reads object symbol sizes directly rather than linking the
# probes. Keep its full set of definitions but emit actual ELF symbols.
set_property(SOURCE src/abi_layout_probe.c
    APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
