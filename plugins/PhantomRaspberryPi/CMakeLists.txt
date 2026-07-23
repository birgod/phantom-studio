cmake_minimum_required(VERSION 3.16)

project(PhantomRaspberryPi C CXX)

option(PH_ENABLE_RASPBERRYPI "Build the PhantomRaspberryPi plugin" OFF)
if(NOT PH_ENABLE_RASPBERRYPI)
    message(STATUS "PhantomRaspberryPi disabled (set PH_ENABLE_RASPBERRYPI=ON to build)")
    return()
endif()

# c-periphery targets the Linux character device / sysfs; there is no meaningful
# build on other platforms.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "PhantomRaspberryPi requires Linux; skipping")
    return()
endif()

# Vendored c-periphery (MIT), compiled as a static lib with its own C standard so
# the plugin stays self-contained (no LGPL libgpiod dependency).
set(CPERIPHERY_DIR ${CMAKE_SOURCE_DIR}/3rdparty/c-periphery)
if(NOT EXISTS ${CPERIPHERY_DIR}/src/gpio.c)
    message(FATAL_ERROR "c-periphery submodule missing: run `git submodule update --init 3rdparty/c-periphery`")
endif()
file(GLOB CPERIPHERY_SOURCES ${CPERIPHERY_DIR}/src/*.c)
add_library(cperiphery STATIC ${CPERIPHERY_SOURCES})
target_include_directories(cperiphery PUBLIC ${CPERIPHERY_DIR}/src)
set_target_properties(cperiphery PROPERTIES
    C_STANDARD 99
    C_EXTENSIONS ON
    POSITION_INDEPENDENT_CODE ON
)

# Character-device GPIO is gated behind a compile-time level that c-periphery's
# own build derives from the kernel headers (v2 ABI on modern kernels, v1 on
# older, 0/sysfs-only if absent). Replicate that probe here, otherwise
# gpio_open_advanced() fails with "built without character device GPIO support".
include(CheckCSourceCompiles)
include(CheckSymbolExists)
check_c_source_compiles(
    "#include <linux/gpio.h>\nint main(void){ GPIO_V2_LINE_FLAG_EVENT_CLOCK_REALTIME; return 0; }"
    PH_HAVE_GPIO_CDEV_V2)
check_symbol_exists(GPIO_GET_LINEEVENT_IOCTL "linux/gpio.h" PH_HAVE_GPIO_CDEV_V1)
if(PH_HAVE_GPIO_CDEV_V2)
    set(PH_GPIO_CDEV_SUPPORT 2)
elseif(PH_HAVE_GPIO_CDEV_V1)
    set(PH_GPIO_CDEV_SUPPORT 1)
else()
    set(PH_GPIO_CDEV_SUPPORT 0)
    message(WARNING "c-periphery: no character-device GPIO headers; GPIO falls back to sysfs")
endif()
target_compile_definitions(cperiphery PRIVATE
    PERIPHERY_GPIO_CDEV_SUPPORT=${PH_GPIO_CDEV_SUPPORT}
    PERIPHERY_VERSION_COMMIT="vendored")

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomRaspberryPi SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomRaspberryPi PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(PhantomRaspberryPi PRIVATE PhEngine cperiphery)

set_target_properties(PhantomRaspberryPi PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
