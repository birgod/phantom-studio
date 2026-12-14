cmake_minimum_required(VERSION 3.27)

project(PhantomNDI CXX)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

ph_plugin_begin(NDI)

find_package(NDI)

if(NOT NDI_FOUND)
    message(STATUS "PhantomNDI: NDI SDK not found, skipping (set NDI_SDK_DIR)")
    return()
endif()

# On Windows the runtime's licence text sits beside the DLL rather than in a
# licenses directory above it, where the bundler looks, so it is named -- as
# "ndi", the name the bundler gives libndi's on the other platforms.
set(PH_NDI_LICENSES "")
if(WIN32)
    set(PH_NDI_LICENSES "ndi=${NDI_RUNTIME_DIR}/Processing.NDI.Lib.Licenses.txt")
endif()

ph_add_plugin(NDI
    LINK         ${NDI_LIBRARY}
    INCLUDE      ${NDI_INCLUDE_DIR}
    RUNTIME_DIRS ${NDI_RUNTIME_DIR}
    LICENSES     ${PH_NDI_LICENSES})

# The runtime ships beside the plugin, so the bundle works on a machine that has
# never installed NDI. That is only possible if the dependency scan resolves the
# SDK's copy rather than a system one (which is deliberately excluded from
# vendoring), which is what this rpath entry is for -- at runtime the module
# finds the vendored copy through $ORIGIN, which comes first.
if(NOT WIN32)
    set_property(TARGET PhantomNDI APPEND
                 PROPERTY BUILD_RPATH "${NDI_LIBRARY_DIR}")
endif()
