# Read by zlib's own CMake project (PspOwnedTransport.cmake). Inflate stays
# at the Release optimization: every compressed response and PNG runs it. The
# compressor runs only for packed web fonts, CompressionStream and the
# diagnostic QR code, so it is built for size.
set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/deflate.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/trees.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/compress.c"
    PROPERTIES COMPILE_OPTIONS -Os)
