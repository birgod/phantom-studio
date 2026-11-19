cmake_minimum_required(VERSION 3.27)

project(PhantomZeroMQ)

ph_plugin_begin(ZeroMQ)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(ZeroMQ CONFIG REQUIRED)

# The package names its target by how it was built. Set before the plugin, as
# its test (added by ph_add_plugin) links the same.
if(TARGET libzmq-static)
    set(PH_ZEROMQ_TARGET libzmq-static)
else()
    set(PH_ZEROMQ_TARGET libzmq)
endif()

ph_add_plugin(ZeroMQ)

target_link_libraries(PhantomZeroMQ PRIVATE ${PH_ZEROMQ_TARGET})
# libzmq's own symbols stay in the module: another plugin may carry another
# libzmq.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomZeroMQ PRIVATE "LINKER:--exclude-libs,ALL")
endif()
