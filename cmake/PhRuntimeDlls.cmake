# The DLLs a Windows executable links, copied beside it after it is linked:
# Windows looks for them there and on PATH, and in System32 first (Windows ML's
# onnxruntime.dll).
#
#   include(PhRuntimeDlls)
#   ph_copy_runtime_dlls(<target> [<add_custom_command options>...])
#   ph_copy_after_build(<target> <directory> <file>...)  any files, the same way
#
# ⚠️ Not `cmake -E copy_if_different`. Every test and the executables share one
# bin directory, so a parallel build has several targets copying the same DLL
# into it at once, and the one that finds it open for writing fails the build
# ("Error copying file (if different) ... Permission denied"). It happens only
# when the DLL is new or has changed there, which is a clean CI build. This
# runs as a script instead (cmake -P), and a copy that fails is tried again:
# by then the other copy is done, and the file is the same.
#
# The files go after `--`, one argument each: a list in a -D value does not
# survive Ninja's nested cmd /C on Windows.

if(CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.27)

    # cmake -P PhRuntimeDlls.cmake -- <directory> <file>...
    set(arguments)
    set(past_separator FALSE)
    math(EXPR last "${CMAKE_ARGC} - 1")
    foreach(index RANGE ${last})
        if(past_separator)
            list(APPEND arguments "${CMAKE_ARGV${index}}")
        elseif(CMAKE_ARGV${index} STREQUAL "--")
            set(past_separator TRUE)
        endif()
    endforeach()
    list(POP_FRONT arguments directory)
    if(NOT directory)
        message(FATAL_ERROR "usage: cmake -P PhRuntimeDlls.cmake -- <directory> <file>...")
    endif()
    file(MAKE_DIRECTORY "${directory}")

    foreach(file IN LISTS arguments)
        get_filename_component(name "${file}" NAME)
        set(attempt 1)
        while(TRUE)
            file(COPY_FILE "${file}" "${directory}/${name}"
                ONLY_IF_DIFFERENT RESULT result)
            if(result STREQUAL "0")
                break()
            endif()
            if(attempt EQUAL 20)
                message(FATAL_ERROR
                    "Copying ${file} to ${directory}: ${result}")
            endif()
            math(EXPR attempt "${attempt} + 1")
            execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.5)
        endwhile()
    endforeach()
    return()
endif()

function(ph_copy_runtime_dlls target)
    if(NOT WIN32)
        return()
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" --
            "$<TARGET_FILE_DIR:${target}>" $<TARGET_RUNTIME_DLLS:${target}>
        COMMAND_EXPAND_LISTS
        ${ARGN})
endfunction()

function(ph_copy_after_build target directory)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" --
            "${directory}" ${ARGN}
        COMMAND_EXPAND_LISTS)
endfunction()
