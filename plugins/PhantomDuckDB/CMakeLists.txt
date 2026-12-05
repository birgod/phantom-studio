cmake_minimum_required(VERSION 3.27)

project(PhantomDuckDB)

ph_plugin_begin(DuckDB)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Shared, shipped beside the plugin (the bundle copies it in): see conanfile.py.
find_package(DuckDB REQUIRED CONFIG)

ph_add_plugin(DuckDB LINK duckdb)
