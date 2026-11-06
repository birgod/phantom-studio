cmake_minimum_required(VERSION 3.15)
project(rplidar_sdk CXX)

# The SDK's own build is a Makefile (Linux, macOS) and Visual Studio solutions
# that build the demo applications with it. RPLIDAR_SDK_DIR is the unpacked
# sdk/ folder; this file sits outside it. The sources are the ones sdk/Makefile
# and workspaces/vc14/rplidar_driver list, less the legacy RPlidarDriver
# wrapper (rplidar_driver.cpp) the Makefile leaves out too.
set(SDK ${RPLIDAR_SDK_DIR})

set(SOURCES
    ${SDK}/src/sl_lidar_driver.cpp
    ${SDK}/src/hal/thread.cpp
    ${SDK}/src/sl_crc.cpp
    ${SDK}/src/sl_serial_channel.cpp
    ${SDK}/src/sl_lidarprotocol_codec.cpp
    ${SDK}/src/sl_async_transceiver.cpp
    ${SDK}/src/sl_tcp_channel.cpp
    ${SDK}/src/sl_udp_channel.cpp
    ${SDK}/src/dataunpacker/dataunpacker.cpp
    ${SDK}/src/dataunpacker/unpacker/handler_capsules.cpp
    ${SDK}/src/dataunpacker/unpacker/handler_hqnode.cpp
    ${SDK}/src/dataunpacker/unpacker/handler_normalnode.cpp)

if(WIN32)
    set(ARCH win32)
elseif(APPLE)
    set(ARCH macOS)
else()
    set(ARCH linux)
endif()
list(APPEND SOURCES
    ${SDK}/src/arch/${ARCH}/net_serial.cpp
    ${SDK}/src/arch/${ARCH}/net_socket.cpp
    ${SDK}/src/arch/${ARCH}/timer.cpp)

add_library(sl_lidar_sdk STATIC ${SOURCES})
target_include_directories(sl_lidar_sdk PRIVATE ${SDK}/include ${SDK}/src
    ${SDK}/src/dataunpacker ${SDK}/src/dataunpacker/unpacker)

if(WIN32)
    # The SDK keys its word size and thread calling convention on WIN32, which
    # its Visual Studio projects define and MSVC does not.
    target_compile_definitions(sl_lidar_sdk PRIVATE WIN32 _LIB)
elseif(APPLE)
    target_compile_definitions(sl_lidar_sdk PRIVATE _MACOS)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # As its Makefile builds it.
    target_compile_options(sl_lidar_sdk PRIVATE -funsigned-char)
endif()

include(GNUInstallDirs)
install(TARGETS sl_lidar_sdk
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${SDK}/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/rplidar_sdk
    FILES_MATCHING PATTERN "*.h")
