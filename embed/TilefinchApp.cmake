# No Python or packaging step for ordinary SDK consumers.
set(Tilefinch_APP_PREVIEW_DIR "${CMAKE_CURRENT_LIST_DIR}/preview")
function(tilefinch_embed_app target manifest)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    get_filename_component(manifest "${manifest}" ABSOLUTE)
    set(pack "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/tilefinch-pack.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}" "${pack}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${pack}" "${manifest}" --dependencies
        OUTPUT_VARIABLE files OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${target}-bundle.c")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${Python3_EXECUTABLE}" "${pack}" "${manifest}" --output "${output}"
        DEPENDS "${manifest}" "${pack}" ${files}
        VERBATIM)
    target_sources("${target}" PRIVATE "${output}")
endfunction()

# Generate before packaging so app.files can list device.js.
function(tilefinch_bind_device target schema directory)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    get_filename_component(schema "${schema}" ABSOLUTE)
    get_filename_component(directory "${directory}" ABSOLUTE)
    set(generator "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/tilefinch-bind.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${schema}" "${generator}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/device.js")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${generator}" "${schema}" "${directory}"
        COMMAND_ERROR_IS_FATAL ANY)
    target_include_directories("${target}" PRIVATE "${directory}")
endfunction()
