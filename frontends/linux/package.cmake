include(GNUInstallDirs)
include("${CMAKE_CURRENT_LIST_DIR}/install-paths.cmake")

set(desktop_data_name tilefinch-desktop)
set(desktop_component tilefinch-desktop)
# Relative destinations follow the install prefix. Explicitly absolute
# destinations stay fixed, including when cmake --install overrides the prefix.
tilefinch_desktop_install_path(desktop_data_root DATADIR "")
tilefinch_desktop_install_path(desktop_library_path LIBDIR "$ORIGIN/")
target_compile_definitions(tilefinch-desktop PRIVATE
    DESKTOP_INSTALLED_DATA="${desktop_data_root}/${desktop_data_name}/")
set_target_properties(tilefinch-desktop PROPERTIES
    INSTALL_RPATH "${desktop_library_path}")

install(TARGETS tilefinch-desktop RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    COMPONENT ${desktop_component})
install(TARGETS tilefinch_core tilefinch_embed LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    COMPONENT ${desktop_component})
install(FILES "${demo}" DESTINATION "${CMAKE_INSTALL_DATADIR}/${desktop_data_name}"
    COMPONENT ${desktop_component})
install(FILES ${fonts} DESTINATION "${CMAKE_INSTALL_DATADIR}/${desktop_data_name}/fonts"
    COMPONENT ${desktop_component})
install(FILES "${CMAKE_CURRENT_LIST_DIR}/org.tilefinch.desktop.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
    COMPONENT ${desktop_component})

# A caller may intentionally choose absolute install destinations. Do not
# run an install smoke against those: --prefix cannot redirect them.
set(desktop_test_can_stage TRUE)
foreach(dir IN ITEMS CMAKE_INSTALL_BINDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_DATADIR)
    if(IS_ABSOLUTE "${${dir}}" OR "${${dir}}" MATCHES "(^|/)[.][.](/|$)")
        set(desktop_test_can_stage FALSE)
    endif()
endforeach()
if(PSP_BROWSER_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING AND desktop_test_can_stage)
    add_test(NAME tilefinch-sdl-desktop-linux-install-tests
        COMMAND "${CMAKE_COMMAND}"
        "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DBUILD_CONFIG=$<CONFIG>"
        "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/linux-install-test"
        "-DBINDIR=${CMAKE_INSTALL_BINDIR}"
        "-DDATADIR=${CMAKE_INSTALL_DATADIR}"
        -P "${CMAKE_CURRENT_LIST_DIR}/test-install.cmake")
    set_tests_properties(tilefinch-sdl-desktop-linux-install-tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
        LABELS "tilefinch;desktop" TIMEOUT 25)
endif()
if(PSP_BROWSER_BUILD_TESTS)
    add_test(NAME tilefinch-sdl-desktop-linux-install-path-tests
        COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/test-install-paths.cmake")
    set_tests_properties(tilefinch-sdl-desktop-linux-install-path-tests
        PROPERTIES LABELS "tilefinch;desktop" TIMEOUT 5)
endif()
