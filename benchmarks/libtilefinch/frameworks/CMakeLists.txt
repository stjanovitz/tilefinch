cmake_minimum_required(VERSION 3.21)
project(frameworks C)
find_package(Tilefinch CONFIG REQUIRED)
add_executable(check-panel check.c)
target_link_libraries(check-panel PRIVATE Tilefinch::Tilefinch)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()
add_test(NAME dashboards COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check.py"
    $<TARGET_FILE:check-panel> 64 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
