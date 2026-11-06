cmake_minimum_required(VERSION 3.16)

project(PhantomPcap CXX)

ph_plugin_begin(Pcap)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(libpcap REQUIRED CONFIG)

# Set before ph_add_plugin, which reads test/: the test compiles the same
# sources. pcap.h includes winsock2.h, and with it windows.h's min / max.
set(PH_PCAP_DEFINITIONS "")
if(WIN32)
    list(APPEND PH_PCAP_DEFINITIONS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

ph_add_plugin(Pcap LINK libpcap::libpcap)

target_compile_definitions(PhantomPcap PRIVATE ${PH_PCAP_DEFINITIONS})

# libpcap is linked in statically; keep its pcap_* to this module rather than
# exporting them under names another plugin's copy also has.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomPcap PRIVATE "LINKER:--exclude-libs,ALL")
endif()
