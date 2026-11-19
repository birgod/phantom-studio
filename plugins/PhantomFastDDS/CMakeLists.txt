cmake_minimum_required(VERSION 3.27)

project(PhantomFastDDS)

ph_plugin_begin(FastDDS)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(fastdds CONFIG REQUIRED)

ph_add_plugin(FastDDS)

target_link_libraries(PhantomFastDDS PRIVATE fastdds)
# Fast DDS's own symbols stay in the module: the ROS plugin's bridge brings
# another Fast DDS into the same process.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomFastDDS PRIVATE "LINKER:--exclude-libs,ALL")
endif()
