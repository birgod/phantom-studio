cmake_minimum_required(VERSION 3.16)

project(PhantomCPeriphery C CXX)

# Support plugin for the Linux SBC board plugins. It builds only when a consumer
# (Raspberry Pi / Jetson) is enabled — those options are set on the cache before
# this directory is configured (it sorts first alphabetically), so the check is
# reliable when they are passed with -D.
if(NOT (PH_ENABLE_RASPBERRYPI OR PH_ENABLE_JETSON))
    message(STATUS "PhantomCPeriphery disabled (no consumer plugin enabled)")
    return()
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "PhantomCPeriphery requires Linux; skipping")
    return()
endif()

# Vendored c-periphery (MIT), compiled as a static lib with its own C standard,
# then absorbed into this plugin's shared object. No LGPL libgpiod dependency.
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

# Character-device GPIO is gated behind a level c-periphery derives from the
# kernel headers; replicate that probe or gpio_open_advanced() fails with
# "built without character device GPIO support".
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

add_library(PhantomCPeriphery SHARED ${SOURCES} ${INCLUDES})

# PUBLIC: board plugins subclass PhCPeripheryProvider, so they inherit this
# include path by linking the target. The c-periphery headers stay PRIVATE.
target_include_directories(PhantomCPeriphery PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(PhantomCPeriphery PRIVATE ${CPERIPHERY_DIR}/src)

target_link_libraries(PhantomCPeriphery PRIVATE PhEngine cperiphery)

set_target_properties(PhantomCPeriphery PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)
