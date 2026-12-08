cmake_minimum_required(VERSION 3.27)

project(PhantomPostgreSQL)

ph_plugin_begin(PostgreSQL)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(PostgreSQL REQUIRED CONFIG)

ph_add_plugin(PostgreSQL)

target_link_libraries(PhantomPostgreSQL PRIVATE PostgreSQL::PostgreSQL)
# libpq and its OpenSSL stay in the module: the engine has its own TLS, and
# another plugin may carry another OpenSSL.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomPostgreSQL PRIVATE "LINKER:--exclude-libs,ALL")
endif()
