cmake_minimum_required(VERSION 3.16)

project(PhantomRSLidar CXX)

ph_plugin_begin(RSLidar)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(rs_driver REQUIRED CONFIG)
find_package(libpcap REQUIRED CONFIG)

# What the driver's headers compile into (they are all templates, so these are
# ours to choose). DIFOP parsing gives the serial number; the receive buffer
# is enlarged so a 128-line scanner does not drop packets between reads. Set
# before ph_add_plugin, which reads test/: the test compiles the same sources.
set(PH_RSLIDAR_DEFINITIONS ENABLE_DIFOP_PARSE ENABLE_MODIFY_RECVBUF)
if(WIN32)
    # The driver includes winsock2.h, and with it windows.h's min / max.
    list(APPEND PH_RSLIDAR_DEFINITIONS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

ph_add_plugin(RSLidar LINK rs_driver::rs_driver libpcap::libpcap)

target_compile_definitions(PhantomRSLidar PRIVATE ${PH_RSLIDAR_DEFINITIONS})

# libpcap is linked in statically; keep its pcap_* to this module rather than
# exporting them under names another plugin's copy also has.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomRSLidar PRIVATE "LINKER:--exclude-libs,ALL")
endif()
