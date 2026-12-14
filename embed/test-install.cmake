cmake_minimum_required(VERSION 3.21)
set(prefix "${TEST_DIR}/installed")
set(moved "${TEST_DIR}/moved")
set(source "${TEST_DIR}/external-source")
set(build "${TEST_DIR}/external-build")
file(REMOVE_RECURSE "${prefix}" "${moved}" "${source}" "${build}")
file(MAKE_DIRECTORY "${source}")
# The child must not inherit a packaging process's staging root.
unset(ENV{DESTDIR})
set(strip_option "")
if(TEST_STRIP)
    set(strip_option --strip)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}"
    --prefix "${prefix}" --config "${CONFIG}" --component tilefinch-embed ${strip_option}
    COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${prefix}" "${moved}")
if(NOT DATADIR)
    set(DATADIR share)
endif()
set(notices "${moved}/${DATADIR}/licenses/tilefinch")
foreach(item IN ITEMS LICENSE THIRD_PARTY_NOTICES.md lexbor/NOTICE quickjs/LICENSE
        freetype/FTL.TXT libwebp/PATENTS public_suffix/LICENSE.MPL-2.0
        public_suffix/README.md fonts/LICENSE-Unifont.txt unicode/LICENSE whatwg/LICENSE
        simde/LICENSE wamr/LICENSE)
    if(NOT EXISTS "${notices}/${item}")
        message(FATAL_ERROR "Missing installed redistribution notice: ${item}")
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files
    "${CMAKE_CURRENT_LIST_DIR}/../LICENSE" "${notices}/LICENSE" COMMAND_ERROR_IS_FATAL ANY)
file(GLOB private_runtime "${moved}/${LIBDIR}/*tilefinch_core*")
if(private_runtime)
    message(FATAL_ERROR "The standalone SDK must not install the application runtime")
endif()
file(COPY "${SAMPLE_DIR}/CMakeLists.txt" "${SAMPLE_DIR}/main.c" DESTINATION "${source}")
if(DESKTOP_FONTS)
    file(COPY "${SAMPLE_DIR}/menus.inc" "${SAMPLE_DIR}/files.inc" DESTINATION "${source}")
    file(COPY ${DESKTOP_FONTS} DESTINATION "${source}/fonts")
    configure_file("${DESKTOP_DEMO}" "${source}/demo.html" COPYONLY)
else()
    file(COPY "${SAMPLE_DIR}/test-font.c" "${SAMPLE_DIR}/test-context.c"
        "${SAMPLE_DIR}/test-services.c" "${SAMPLE_DIR}/test-storage.c"
        "${SAMPLE_DIR}/test-interface.c" "${SAMPLE_DIR}/test-cxx.cpp"
        "${SAMPLE_DIR}/test-portable.c" DESTINATION "${source}")
    configure_file("${TEST_FONT}" "${source}/local.ttf" COPYONLY)
endif()
file(GLOB headers "${moved}/${INCLUDEDIR}/tilefinch/*")
set(expected advanced.h cancellation.h embed.h gamepad.h host.h
    page_tools.h transfers.h turn.h view.h view_limits.h view_tabs.h)
list(TRANSFORM expected PREPEND "${moved}/${INCLUDEDIR}/tilefinch/")
if(NOT headers STREQUAL expected)
    message(FATAL_ERROR "The installed SDK must expose only the public embedding headers")
endif()
# Optional native services must never become dependencies of the reusable SDK.
foreach(header IN LISTS headers)
    file(READ "${header}" contents)
    string(TOLOWER "${contents}" contents)
    if(contents MATCHES "youtube|youtu[.]be|ytimg|googlevideo")
        message(FATAL_ERROR "Application provider leaked into ${header}")
    endif()
endforeach()
file(GLOB shared_libs "${moved}/${LIBDIR}/libtilefinch.*")
if(NOT shared_libs)
    message(FATAL_ERROR "Standalone library missing from relocated SDK")
endif()
foreach(lib IN LISTS shared_libs)
    file(STRINGS "${lib}" provider_matches
        REGEX "[Yy][Oo][Uu][Tt][Uu][Bb][Ee]|youtu[.]be|ytimg|googlevideo|YTBANNER|YTCHSWITCH|YTRESULTS|YTLOGIN" LIMIT_COUNT 1)
    if(provider_matches)
        message(FATAL_ERROR "Application provider leaked into ${lib}")
    endif()
endforeach()
set(cross_args)
if(SDK_CROSS)
    if(SDK_TOOLCHAIN)
        list(APPEND cross_args "-DCMAKE_TOOLCHAIN_FILE=${SDK_TOOLCHAIN}")
    else()
        list(APPEND cross_args "-DCMAKE_SYSTEM_NAME=${SDK_SYSTEM}"
             "-DCMAKE_SYSTEM_PROCESSOR=${SDK_PROCESSOR}")
    endif()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${build}" ${cross_args}
    "-DCMAKE_CROSSCOMPILING_EMULATOR=${SDK_EMULATOR}"
    "-DTILEFINCH_TEST_POINTER_BYTES=${POINTER_BYTES}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DCMAKE_BUILD_TYPE=${CONFIG}"
    "-DTilefinch_DIR=${moved}/${LIBDIR}/cmake/Tilefinch"
    "-DTilefinchEmbed_DIR=${moved}/${LIBDIR}/cmake/TilefinchEmbed"
    "-DSDL3_DIR=${SDL3_DIR}" "-DFONT_NAMES=${FONT_NAMES}"
    "-DTILEFINCH_EMBED_TEST_FONT=${source}/local.ttf"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --config "${CONFIG}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${build}"
    -C "${CONFIG}" --output-on-failure
    WORKING_DIRECTORY "${TEST_DIR}" COMMAND_ERROR_IS_FATAL ANY)
