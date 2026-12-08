cmake_minimum_required(VERSION 3.27)

project(PhantomSQLite)

ph_plugin_begin(SQLite)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(SQLite3 REQUIRED CONFIG)

ph_add_plugin(SQLite)

target_link_libraries(PhantomSQLite PRIVATE SQLite::SQLite3)
# SQLite's own symbols stay in the module: another library in the process may
# carry another SQLite.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomSQLite PRIVATE "LINKER:--exclude-libs,ALL")
endif()
