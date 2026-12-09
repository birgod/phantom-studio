# PH_SANITIZE: sanitizers for this repository's own code, as -fsanitize= takes
# them (address, thread, undefined, or a list: address,undefined).
#
# Our targets only, not CMAKE_CXX_FLAGS: the vendored shader compiler runs during
# the build, and a report from it would fail the build. The Conan packages stay
# uninstrumented too (ThreadSanitizer may then report races inside them).

set(PH_SANITIZE "" CACHE STRING "Sanitizers for our own code (-fsanitize=)")

# Called once, after ph_precompile_headers(): its shared headers are compiled
# with the flags of the targets that read them, or GCC refuses them.
function(ph_sanitize)
    if(NOT PH_SANITIZE)
        return()
    endif()
    if(MSVC)
        message(FATAL_ERROR "PH_SANITIZE is for GCC and Clang")
    endif()
    message(STATUS "Sanitizers: ${PH_SANITIZE}")
    # ⚠️ undefined's vptr check reads the typeinfo of every class it casts, and
    # packages built without RTTI (Jolt) have none: the link fails.
    set(NO_VPTR "")
    if(PH_SANITIZE MATCHES "undefined")
        set(NO_VPTR -fno-sanitize=vptr)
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
        target_compile_options(${TARGET_NAME} PRIVATE
            -fsanitize=${PH_SANITIZE} ${NO_VPTR} -fno-omit-frame-pointer)
        target_link_options(${TARGET_NAME} PRIVATE
            -fsanitize=${PH_SANITIZE} ${NO_VPTR})
    endforeach()
endfunction()
