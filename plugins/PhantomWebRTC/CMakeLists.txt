cmake_minimum_required(VERSION 3.27)

project(PhantomWebRTC CXX)

ph_plugin_begin(WebRTC)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(LibDataChannel CONFIG REQUIRED)
find_package(Opus CONFIG REQUIRED)

# Set before the plugin, as its test (added by ph_add_plugin) links the same.
set(PH_WEBRTC_LIBS LibDataChannel::LibDataChannel Opus::opus)

ph_add_plugin(WebRTC)

target_link_libraries(PhantomWebRTC PRIVATE ${PH_WEBRTC_LIBS})
# OpenSSL, libjuice, usrsctp and libsrtp stay inside the module: another
# plugin may carry its own copies.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomWebRTC PRIVATE "LINKER:--exclude-libs,ALL")
endif()
