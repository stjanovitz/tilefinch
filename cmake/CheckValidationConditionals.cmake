# Validation-log conditionals in engine sources must only decrease.
#
# TILEFINCH_PSP_VALIDATION_LOG marks code that only a PSP validation build
# compiles. A conditional on it inside an engine function puts report
# formatting and before-and-after arithmetic between the lines of the logic
# it measures. The replacement is a probe (src/tf_probe.h): one line that
# every other build drops together with its arguments, and whose body lives
# in a file only validation builds compile. This check keeps the remaining
# conditionals from growing back.
#
# What is counted: every preprocessor line that opens or continues a
# conditional (#if, #ifdef, #ifndef, #elif) and names
# TILEFINCH_PSP_VALIDATION_LOG, in every .c, .h and .inc file under src/,
# embed/, internal/ and include/. Directories named `generated` are skipped,
# and so is src/tf_probe.h, the one header whose job is to turn the switch
# into the probe macros. A directive continued with a backslash counts as
# one line, wherever the macro sits in it. #else and #endif are not counted.
# Comments and strings are not stripped: only a line whose first character
# after indentation is '#' is a directive, here as for the compiler.
#
# Two numbers are kept, and each may only go down:
#   - conditionals: the lines counted above;
#   - files: the files that hold at least one.
# Lower a limit in the same commit that removes conditionals. A file that
# only validation builds compile (a probes unit or probes seam, see
# src/tf_probe.h, or one of the PSP application's validation units) needs
# no conditional of its own: its CMake source list or its TF_PROBE_SEAM
# include carries the switch.
#
#   cmake -DTILEFINCH_SOURCE_DIR=<repo> -P CheckValidationConditionals.cmake
#
# checks the ratchet. With -DTILEFINCH_VALIDATION_CONDITIONALS_EXPECT="a;b"
# it instead requires exactly those two counts (the counter's own test).
# With -DTILEFINCH_VALIDATION_CONDITIONALS_REPORT=ON it also prints the
# count per file, highest first.

if(NOT DEFINED TILEFINCH_SOURCE_DIR)
    message(FATAL_ERROR "CheckValidationConditionals requires TILEFINCH_SOURCE_DIR")
endif()
get_filename_component(TILEFINCH_SOURCE_DIR "${TILEFINCH_SOURCE_DIR}" ABSOLUTE)

# Measured when this check was added (2026-12-20): 807 conditionals in 134
# files.
set(validation_conditional_limit 637)
set(validation_conditional_file_limit 122)

set(validation_conditional_sources)
foreach(root IN ITEMS src embed internal include)
    file(GLOB_RECURSE found
        "${TILEFINCH_SOURCE_DIR}/${root}/*.c"
        "${TILEFINCH_SOURCE_DIR}/${root}/*.h"
        "${TILEFINCH_SOURCE_DIR}/${root}/*.inc")
    foreach(source IN LISTS found)
        if(NOT source MATCHES "/generated/"
           AND NOT source STREQUAL "${TILEFINCH_SOURCE_DIR}/src/tf_probe.h")
            list(APPEND validation_conditional_sources "${source}")
        endif()
    endforeach()
endforeach()
if(NOT validation_conditional_sources)
    message(FATAL_ERROR "No engine sources under ${TILEFINCH_SOURCE_DIR}")
endif()
list(SORT validation_conditional_sources)

set(validation_conditional_total 0)
set(validation_conditional_files 0)
set(validation_conditional_rows)
foreach(source IN LISTS validation_conditional_sources)
    file(READ "${source}" text)
    # Only files that name the macro need the slower line scan.
    string(FIND "${text}" "TILEFINCH_PSP_VALIDATION_LOG" position)
    if(position EQUAL -1)
        continue()
    endif()
    # A semicolon would split the match list below; a bracket would break
    # CMake's own list handling. Neither changes whether a line is a
    # conditional naming the macro.
    string(REGEX REPLACE "[][;]" " " text "${text}")
    # Join continued lines so the whole directive is one line.
    string(REGEX REPLACE "\\\\\r?\n" " " text "${text}")
    string(REGEX MATCHALL
        "(^|\n)[ \t]*#[ \t]*(if|ifdef|ifndef|elif)[^A-Za-z0-9_\n][^\n]*TILEFINCH_PSP_VALIDATION_LOG"
        matches "${text}")
    list(LENGTH matches count)
    if(count GREATER 0)
        math(EXPR validation_conditional_total
            "${validation_conditional_total} + ${count}")
        math(EXPR validation_conditional_files
            "${validation_conditional_files} + 1")
        file(RELATIVE_PATH relative "${TILEFINCH_SOURCE_DIR}" "${source}")
        # Zero-padded so a text sort orders by count.
        string(LENGTH "${count}" digits)
        math(EXPR padding "5 - ${digits}")
        string(REPEAT "0" ${padding} zeros)
        list(APPEND validation_conditional_rows "${zeros}${count} ${relative}")
    endif()
endforeach()

if(TILEFINCH_VALIDATION_CONDITIONALS_REPORT)
    list(SORT validation_conditional_rows ORDER DESCENDING)
    foreach(row IN LISTS validation_conditional_rows)
        string(REGEX REPLACE "^0+" "" row "${row}")
        message(STATUS "${row}")
    endforeach()
endif()

if(DEFINED TILEFINCH_VALIDATION_CONDITIONALS_EXPECT)
    set(actual "${validation_conditional_total};${validation_conditional_files}")
    if(NOT "${actual}" STREQUAL "${TILEFINCH_VALIDATION_CONDITIONALS_EXPECT}")
        message(FATAL_ERROR
            "Validation-log conditional counts are ${actual}; "
            "expected ${TILEFINCH_VALIDATION_CONDITIONALS_EXPECT}")
    endif()
    return()
endif()

if(validation_conditional_total GREATER validation_conditional_limit)
    message(FATAL_ERROR
        "Validation-log conditionals grew to ${validation_conditional_total}; "
        "nonincreasing ceiling is ${validation_conditional_limit}. Put the "
        "report behind a probe (src/tf_probe.h) and its formatting in a "
        "file only validation builds compile, instead of a new "
        "TILEFINCH_PSP_VALIDATION_LOG conditional.")
endif()
if(validation_conditional_files GREATER validation_conditional_file_limit)
    message(FATAL_ERROR
        "Files with a validation-log conditional grew to "
        "${validation_conditional_files}; nonincreasing ceiling is "
        "${validation_conditional_file_limit}. A new file reaches validation "
        "code through a probe (src/tf_probe.h), not its own conditional.")
endif()
message(STATUS
    "Validation-log conditionals: "
    "${validation_conditional_total}/${validation_conditional_limit} in "
    "${validation_conditional_files}/${validation_conditional_file_limit} files")
