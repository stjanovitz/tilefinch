cmake_minimum_required(VERSION 3.21)
project(tilefinch_qt LANGUAGES CXX)

# Standalone consumer: no engine source tree or PSP build required.
find_package(Tilefinch CONFIG REQUIRED)
find_package(Qt6 6.2 CONFIG REQUIRED COMPONENTS Widgets)
find_file(TILEFINCH_QT_FONT NAMES DejaVuSans.ttf LiberationSans-Regular.ttf
    PATHS /usr/share/fonts /usr/local/share/fonts
    PATH_SUFFIXES truetype/dejavu truetype/liberation2 dejavu liberation
    REQUIRED)

add_library(browser STATIC browser.cpp)
target_compile_features(browser PUBLIC cxx_std_17)
target_compile_definitions(browser PRIVATE DEFAULT_FONT="${TILEFINCH_QT_FONT}")
target_link_libraries(browser PUBLIC Tilefinch::Tilefinch Qt6::Widgets)
option(TILEFINCH_QT_AUDIO "Play short local audio clips with Qt Multimedia" ON)
if(TILEFINCH_QT_AUDIO)
    find_package(Qt6Multimedia 6.2 QUIET)
    if(TARGET Qt6::Multimedia)
        target_link_libraries(browser PUBLIC Qt6::Multimedia)
        target_compile_definitions(browser PUBLIC TILEFINCH_QT_AUDIO=1)
    else()
        message(STATUS "Qt Multimedia not found; local audio disabled")
    endif()
endif()
add_executable(tilefinch-qt main.cpp)
target_link_libraries(tilefinch-qt PRIVATE browser)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.2 CONFIG REQUIRED COMPONENTS Test Network)
    add_executable(qt-smoke test.cpp)
    set_target_properties(qt-smoke PROPERTIES AUTOMOC ON)
    target_link_libraries(qt-smoke PRIVATE browser Qt6::Test Qt6::Network)
    add_test(NAME tilefinch-qt-smoke COMMAND qt-smoke)
    set_tests_properties(tilefinch-qt-smoke PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()
