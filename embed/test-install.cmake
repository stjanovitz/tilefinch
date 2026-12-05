cmake_minimum_required(VERSION 3.21)
set(prefix "${TEST_DIR}/installed")
set(moved "${TEST_DIR}/moved")
set(source "${TEST_DIR}/external-source")
set(build "${TEST_DIR}/external-build")
file(REMOVE_RECURSE "${prefix}" "${moved}" "${source}" "${build}")
file(MAKE_DIRECTORY "${source}")
# The child must not inherit a packaging process's staging root.
unset(ENV{DESTDIR})
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}"
    --prefix "${prefix}" --config "${CONFIG}" --component tilefinch-embed
    COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${prefix}" "${moved}")
file(COPY "${SAMPLE_DIR}/CMakeLists.txt" "${SAMPLE_DIR}/main.c"
    "${SAMPLE_DIR}/test-font.c" DESTINATION "${source}")
configure_file("${TEST_FONT}" "${source}/local.ttf" COPYONLY)
file(GLOB headers "${moved}/${INCLUDEDIR}/tilefinch/*")
if(NOT headers STREQUAL "${moved}/${INCLUDEDIR}/tilefinch/embed.h")
    message(FATAL_ERROR "The installed SDK must expose just the embedding header")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${build}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DCMAKE_BUILD_TYPE=${CONFIG}"
    "-DTilefinchEmbed_DIR=${moved}/${LIBDIR}/cmake/TilefinchEmbed"
    "-DTILEFINCH_EMBED_TEST_FONT=${source}/local.ttf"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --config "${CONFIG}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${build}"
    -C "${CONFIG}" --output-on-failure
    WORKING_DIRECTORY "${TEST_DIR}" COMMAND_ERROR_IS_FATAL ANY)
