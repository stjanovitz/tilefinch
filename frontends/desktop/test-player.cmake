# Generate a tiny two-track test without committing media or requiring x264.
set(clip "${CMAKE_CURRENT_BINARY_DIR}/player-smoke.mp4")
execute_process(COMMAND "${FFMPEG}" -nostdin -v error -y
    -f lavfi -i color=c=red:s=96x64:r=24 -f lavfi -i sine=frequency=440
    -t 0.6 -c:v mpeg4 -bf 2 -pix_fmt yuv420p -c:a aac "${clip}"
    RESULT_VARIABLE generated TIMEOUT 5)
if(NOT generated EQUAL 0)
    message(FATAL_ERROR "Could not generate desktop player fixture")
endif()
execute_process(COMMAND "${APP}" --media "${clip}" --smoke player-smoke.txt
    RESULT_VARIABLE played TIMEOUT 8)
file(REMOVE "${clip}")
if(NOT played EQUAL 0)
    message(FATAL_ERROR "Desktop playback, pause, seek, cancel or replay failed")
endif()
execute_process(COMMAND "${APP}" --media "${CMAKE_CURRENT_LIST_FILE}" --smoke player-invalid.txt
    RESULT_VARIABLE refused TIMEOUT 3)
if(NOT "${refused}" STREQUAL "1")
    message(FATAL_ERROR "Invalid media not rejected normally")
endif()
