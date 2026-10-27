cmake_minimum_required(VERSION 3.15)
project(spout2 CXX)

# SpoutDX and the part of SpoutGL it is built on, as the SDK's own
# SpoutDX_static lists them -- but not through the SDK's CMakeLists, which
# switches the whole build to the static CRT (/MT) with add_compile_options.
# The OpenGL half of SpoutGL is not needed: SpoutDX is Direct3D 11 only.
# SPOUT2_SRC_DIR is the unpacked source; this file sits above it.
set(SDK ${SPOUT2_SRC_DIR}/SPOUTSDK)

set(SPOUTDX_HEADERS
    ${SDK}/SpoutDirectX/SpoutDX/SpoutDX.h
    ${SDK}/SpoutGL/SpoutCommon.h
    ${SDK}/SpoutGL/SpoutCopy.h
    ${SDK}/SpoutGL/SpoutDirectX.h
    ${SDK}/SpoutGL/SpoutFrameCount.h
    ${SDK}/SpoutGL/SpoutSenderNames.h
    ${SDK}/SpoutGL/SpoutSharedMemory.h
    ${SDK}/SpoutGL/SpoutUtils.h)

add_library(SpoutDX
    ${SDK}/SpoutDirectX/SpoutDX/SpoutDX.cpp
    ${SDK}/SpoutGL/SpoutCopy.cpp
    ${SDK}/SpoutGL/SpoutDirectX.cpp
    ${SDK}/SpoutGL/SpoutFrameCount.cpp
    ${SDK}/SpoutGL/SpoutSenderNames.cpp
    ${SDK}/SpoutGL/SpoutSharedMemory.cpp
    ${SDK}/SpoutGL/SpoutUtils.cpp)
# Installed side by side, SpoutDX.h finds the SpoutGL headers next to it
# (__has_include) rather than up the repository's folder structure.
target_include_directories(SpoutDX PRIVATE
    ${SDK}/SpoutDirectX/SpoutDX
    ${SDK}/SpoutGL)
target_link_libraries(SpoutDX PUBLIC
    d3d11 dxgi winmm advapi32 comctl32 shell32 version psapi)
set_target_properties(SpoutDX PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    PUBLIC_HEADER "${SPOUTDX_HEADERS}")
if(BUILD_SHARED_LIBS)
    target_compile_definitions(SpoutDX PRIVATE SPOUT_BUILD_DLL)
endif()
if(MSVC)
    # Third-party code: its warnings are not ours to fix.
    target_compile_options(SpoutDX PRIVATE /W0)
endif()

include(GNUInstallDirs)
install(TARGETS SpoutDX
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
