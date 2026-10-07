# Locate the Steinberg ASIO SDK.
#
# Lives with the plugin: the SDK is this plugin's dependency and nobody else's.
# Point ASIO_SDK_DIR at an unpacked copy (https://www.steinberg.net/asiosdk).
# Absent, AsioSdk_FOUND is false and the plugin is not built.
#
# Nothing of it is vendored, and nothing of it is compiled: the SDK may not be
# redistributed under Steinberg's own licence, and its other licence is GPLv3,
# which this repository is not under. The plugin reads three headers -- the
# driver interface and the types it speaks -- and talks to the driver through
# them. Which of the SDK's two licences a build is made under is the builder's
# decision, and has to be made before the plugin is shipped.
#
# Sets: AsioSdk_FOUND, ASIOSDK_INCLUDE_DIR

set(_ASIOSDK_SEARCH_ROOTS)
if(DEFINED ASIO_SDK_DIR)
    list(APPEND _ASIOSDK_SEARCH_ROOTS "${ASIO_SDK_DIR}")
endif()
if(DEFINED ENV{ASIO_SDK_DIR})
    list(APPEND _ASIOSDK_SEARCH_ROOTS "$ENV{ASIO_SDK_DIR}")
endif()

find_path(ASIOSDK_INCLUDE_DIR
    NAMES iasiodrv.h
    HINTS ${_ASIOSDK_SEARCH_ROOTS}
    PATH_SUFFIXES common
    NO_DEFAULT_PATH
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(AsioSdk
    REQUIRED_VARS ASIOSDK_INCLUDE_DIR)
mark_as_advanced(ASIOSDK_INCLUDE_DIR)
