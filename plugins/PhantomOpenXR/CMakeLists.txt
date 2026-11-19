cmake_minimum_required(VERSION 3.27)

project(PhantomOpenXR CXX)

ph_plugin_begin(OpenXR)

# No runtime on macOS, and so nothing to talk to.
if(APPLE)
    message(STATUS "PhantomOpenXR: there is no OpenXR runtime on macOS")
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The loader finds whichever runtime the machine has (SteamVR, Monado, Meta's),
# by itself: static, absorbed into the module. The headset is given pictures in
# the API the engine draws with: Vulkan, which is only headers here -- the
# library is opened at run time, since a machine without one simply has no
# headset to speak of -- or Direct3D 12 on Windows, which every Windows has.
find_package(openxr-loader CONFIG REQUIRED)
find_package(VulkanHeaders CONFIG REQUIRED)

set(PH_OPENXR_GRAPHICS_LIBS openxr-loader::openxr-loader Vulkan::Headers
    ${CMAKE_DL_LIBS})
if(WIN32)
    list(APPEND PH_OPENXR_GRAPHICS_LIBS d3d12 dxgi)
endif()

ph_add_plugin(OpenXR
    NO_VENDOR_DEPS
    LINK ${PH_OPENXR_GRAPHICS_LIBS})

# The loader's json parser and anything else in it stay in here.
if(NOT WIN32)
    target_link_options(PhantomOpenXR PRIVATE "LINKER:--exclude-libs,ALL")
endif()
