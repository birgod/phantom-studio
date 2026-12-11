cmake_minimum_required(VERSION 3.27)

project(PhantomOuster CXX)

ph_plugin_begin(Ouster)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OusterSDK REQUIRED CONFIG)

# Set before ph_add_plugin, which reads test/: the test compiles the same
# sources. The SDK's headers bring windows.h, and with it its min / max, and
# use M_PI, which MSVC's <cmath> defines only when asked.
set(PH_OUSTER_DEFINITIONS "")
if(MSVC)
    list(APPEND PH_OUSTER_DEFINITIONS NOMINMAX _USE_MATH_DEFINES)
endif()

ph_add_plugin(Ouster LINK OusterSDK::ouster_sensor OusterSDK::ouster_pcap)

target_compile_definitions(PhantomOuster PRIVATE ${PH_OUSTER_DEFINITIONS})
# The shared precompiled header read <cmath> without _USE_MATH_DEFINES.
if(MSVC)
    set_target_properties(PhantomOuster PROPERTIES PH_NO_SHARED_PCH ON)
endif()

# The SDK and its dependencies (OpenSSL, curl, libpcap, libtins) are linked in
# statically; keep their symbols to this module.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomOuster PRIVATE "LINKER:--exclude-libs,ALL")
endif()
