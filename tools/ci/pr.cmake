# Initial cache for CI's build (cmake -C): the engine, the editor, the runtime,
# the tests, and the plugins tools/ci/plan.py chose, as PH_CI_PLUGINS in the
# environment ("A;B", empty for none).
set(CMAKE_BUILD_TYPE Release CACHE STRING "")
# The larger pipelines take a second or two to compile on macOS' runner, and over
# ten on Windows', which renders in software (WARP): once for each program, not
# each case. Linux still has each case in a process of its own.
if(CMAKE_HOST_WIN32 OR CMAKE_HOST_APPLE)
    set(PH_GPU_TESTS_BY_PROGRAM ON CACHE BOOL "" FORCE)
endif()
if(NOT DEFINED ENV{PH_CI_PLUGINS})
    message(FATAL_ERROR "Set PH_CI_PLUGINS: tools/ci/plan.py --list <platform>")
endif()
# Forced, so a build tree made before a plugin joined the set picks it up.
set(PH_CI_PLUGINS "$ENV{PH_CI_PLUGINS}")
foreach(ID IN LISTS PH_CI_PLUGINS)
    string(TOUPPER "${ID}" ID)
    set(PH_ENABLE_${ID} ON CACHE BOOL "" FORCE)
endforeach()
