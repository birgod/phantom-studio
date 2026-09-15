cmake_minimum_required(VERSION 3.16)

project(PhantomDime)

ph_plugin_begin(Dime)

if(USE_CONAN)
    # dime's release still declares cmake_minimum_required(2.8), which CMake 4
    # refuses before any toolchain file is read, so only the environment reaches
    # it.
    set(ENV{CMAKE_POLICY_VERSION_MINIMUM} 3.5)
    conan_install()
    unset(ENV{CMAKE_POLICY_VERSION_MINIMUM})
endif()

find_package(dime CONFIG REQUIRED)

ph_add_plugin(Dime LINK dime::dime)
