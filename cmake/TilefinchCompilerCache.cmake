set(TILEFINCH_WORKTREE_CCACHE "" CACHE STRING
    "Optional absolute directory for sharing ccache across host worktrees")
if(NOT PSP_BROWSER_USE_COMPILER_CACHE OR CMAKE_C_COMPILER_LAUNCHER)
    return()
endif()

if(TILEFINCH_WORKTREE_CCACHE AND NOT CMAKE_CROSSCOMPILING AND NOT PSP)
    if(NOT IS_ABSOLUTE "${TILEFINCH_WORKTREE_CCACHE}")
        message(FATAL_ERROR "TILEFINCH_WORKTREE_CCACHE must be absolute")
    endif()
    find_program(_tilefinch_ccache NAMES ccache NO_CACHE REQUIRED)
    # Resolve includes in this checkout before every lookup: a new generated
    # header can shadow one which was used in another worktree.
    set(CMAKE_C_COMPILER_LAUNCHER "${_tilefinch_ccache}"
        "cache_dir=${TILEFINCH_WORKTREE_CCACHE}" "base_dir=${CMAKE_SOURCE_DIR}"
        "direct_mode=false")
    # CMake snapshots the launcher when each target is created. The font
    # dependencies predate this include; keep their archives and depfiles
    # local but let compatible object files use the same checked cache.
    foreach(_dep IN ITEMS freetype tilefinch_brotli_decode tilefinch_brotli_test_encode)
        if(TARGET ${_dep})
            get_property(_has_launcher TARGET ${_dep} PROPERTY C_COMPILER_LAUNCHER SET)
            if(NOT _has_launcher)
                set_property(TARGET ${_dep} PROPERTY C_COMPILER_LAUNCHER
                    "${CMAKE_C_COMPILER_LAUNCHER}")
            endif()
        endif()
    endforeach()
    unset(_has_launcher)
    message(STATUS "Worktree compiler cache: ${TILEFINCH_WORKTREE_CCACHE}")
else()
    find_program(PSP_BROWSER_COMPILER_CACHE NAMES ccache sccache NO_CACHE)
    if(PSP_BROWSER_COMPILER_CACHE)
        set(CMAKE_C_COMPILER_LAUNCHER "${PSP_BROWSER_COMPILER_CACHE}")
        message(STATUS "Compiler cache: ${PSP_BROWSER_COMPILER_CACHE}")
    endif()
endif()
