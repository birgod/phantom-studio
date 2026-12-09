# PH_SANITIZE: sanitizers for this repository's own code, as -fsanitize= takes
# them (address, thread, undefined, or a list: address,undefined).
#
# Our targets only, not CMAKE_CXX_FLAGS: the vendored shader compiler runs during
# the build, and a report from it would fail the build. The Conan packages stay
# uninstrumented too (ThreadSanitizer may then report races inside them).

set(PH_SANITIZE "" CACHE STRING "Sanitizers for our own code (-fsanitize=)")

# PH_DEBUG_INFO: debug information for our own code, in an optimized build. The
# code is the same as without it, so a crash only the optimized build has stays,
# and the debugger can say on which line and with what. Compressed: a whole
# build's worth does not fit on a CI runner otherwise.
option(PH_DEBUG_INFO "Debug information for our own code (-g)" OFF)

# Called once, after ph_precompile_headers(): its shared headers are compiled
# with the flags of the targets that read them, or GCC refuses them.
function(ph_sanitize)
    if(NOT PH_SANITIZE AND NOT PH_DEBUG_INFO)
        return()
    endif()
    if(MSVC)
        message(FATAL_ERROR "PH_SANITIZE and PH_DEBUG_INFO are for GCC and Clang")
    endif()
    set(COMPILE "")
    set(LINK "")
    if(PH_SANITIZE)
        message(STATUS "Sanitizers: ${PH_SANITIZE}")
        list(APPEND COMPILE -fsanitize=${PH_SANITIZE} -fno-omit-frame-pointer)
        list(APPEND LINK -fsanitize=${PH_SANITIZE})
        # ⚠️ undefined's vptr check reads the typeinfo of every class it casts,
        # and packages built without RTTI (Jolt) have none: the link fails.
        if(PH_SANITIZE MATCHES "undefined")
            list(APPEND COMPILE -fno-sanitize=vptr)
            list(APPEND LINK -fno-sanitize=vptr)
        endif()
    endif()
    if(PH_DEBUG_INFO)
        list(APPEND COMPILE -g -gz)
    endif()
    ph_own_targets(TARGETS)
    list(APPEND TARGETS
        PhPrecompiledLibrary PhPrecompiledExecutable PhPrecompiledEditor)
    foreach(TARGET_NAME IN LISTS TARGETS)
        if(NOT TARGET ${TARGET_NAME})
            continue()
        endif()
        get_target_property(TYPE ${TARGET_NAME} TYPE)
        if(NOT TYPE MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        target_compile_options(${TARGET_NAME} PRIVATE ${COMPILE})
        target_link_options(${TARGET_NAME} PRIVATE ${LINK})
    endforeach()
endfunction()
