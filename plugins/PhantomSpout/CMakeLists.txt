cmake_minimum_required(VERSION 3.16)

project(PhantomSpout CXX)

ph_plugin_begin(Spout)

# Spout shares Direct3D 11 textures between processes, so there is nothing to
# build anywhere but Windows.
if(NOT WIN32)
    return()
endif()

set(SPOUT2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/Spout2/SPOUTSDK")
if(NOT EXISTS "${SPOUT2_DIR}/SpoutDirectX/SpoutDX/SpoutDX.cpp")
    message(STATUS "PhantomSpout: Spout2 submodule missing, skipping "
                   "(git submodule update --init plugins/PhantomSpout/3rdparty/Spout2)")
    return()
endif()

# SpoutDX and the part of SpoutGL it is built on, as the SDK's own
# SpoutDX_static lists them -- but not through the SDK's CMakeLists, which
# switches the whole build to the static CRT (/MT) with add_compile_options.
# The OpenGL half of SpoutGL is not needed: everything here is Direct3D 11.
add_library(PhSpoutDX STATIC
    ${SPOUT2_DIR}/SpoutDirectX/SpoutDX/SpoutDX.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutCopy.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutDirectX.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutFrameCount.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutSenderNames.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutSharedMemory.cpp
    ${SPOUT2_DIR}/SpoutGL/SpoutUtils.cpp
)
target_include_directories(PhSpoutDX PUBLIC
    ${SPOUT2_DIR}/SpoutDirectX/SpoutDX
    ${SPOUT2_DIR}/SpoutGL
)
set_target_properties(PhSpoutDX PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(PhSpoutDX PUBLIC
    d3d11 dxgi winmm advapi32 comctl32 shell32 version psapi)
if(MSVC)
    # Third-party code: its warnings are not ours to fix.
    target_compile_options(PhSpoutDX PRIVATE /W0)
endif()

ph_add_plugin(Spout LINK PhSpoutDX)

# Spout's headers pull in windows.h; keep its min/max macros away from the
# standard library in this plugin's own sources.
target_compile_definitions(PhantomSpout PRIVATE NOMINMAX)

# The licence of the SDK compiled into the plugin travels with it.
add_custom_command(TARGET PhantomSpout POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${PH_PLUGIN_DIR}/Spout/licenses/third_party/spout2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/Spout2/LICENSE"
        "${PH_PLUGIN_DIR}/Spout/licenses/third_party/spout2/LICENSE"
    VERBATIM
)
