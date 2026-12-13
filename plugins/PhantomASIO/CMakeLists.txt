cmake_minimum_required(VERSION 3.27)

project(PhantomASIO CXX)

ph_plugin_begin(ASIO)

# ASIO is a Windows driver model, so there is no plugin to build anywhere
# else. The half of it that knows nothing about Windows -- the sample formats,
# and everything a stream does with a driver -- is still tested wherever the
# engine is, against a driver that is not one: that half is most of the code,
# and the machines that build this repository most often are not Windows.
if(NOT WIN32)
    if(PH_ENABLE_TESTING)
        add_subdirectory(test)
    endif()
    set_property(GLOBAL APPEND PROPERTY PH_TESTS_ONLY_PLUGINS ASIO)
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Steinberg's ASIO SDK, of which nothing is vendored and nothing is compiled:
# the SDK may not be redistributed under Steinberg's own licence, and its other
# licence is GPLv3, which this repository is not under. The plugin reads three
# headers -- the driver interface and the types it speaks -- and talks to the
# driver through them. Which of the SDK's two licences a build is made under is
# the builder's decision, and has to be made before the plugin is shipped.
find_package(asiosdk CONFIG REQUIRED)

ph_add_plugin(ASIO
    LINK ole32 advapi32 user32 asiosdk::asiosdk)
