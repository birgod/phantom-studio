cmake_minimum_required(VERSION 3.27)

project(PhantomMariaDB)

ph_plugin_begin(MariaDB)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# MariaDB Connector/C is LGPL, so it stays a shared library the plugin links
# against and ships beside (the bundle copies it in) -- never absorbed. Its
# OpenSSL and its ways of signing in are inside it (the local recipe).
find_package(mariadb-connector-c REQUIRED CONFIG)

ph_add_plugin(MariaDB LINK mariadb-connector-c::mariadb-connector-c)
