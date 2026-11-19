cmake_minimum_required(VERSION 3.27)

project(PhantomOuster CXX)

ph_plugin_begin(Ouster)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OusterSDK REQUIRED CONFIG)

ph_add_plugin(Ouster LINK OusterSDK::ouster_sensor OusterSDK::ouster_pcap)

# The SDK and its dependencies (OpenSSL, curl, libpcap, libtins) are linked in
# statically; keep their symbols to this module.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomOuster PRIVATE "LINKER:--exclude-libs,ALL")
endif()
