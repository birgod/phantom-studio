cmake_minimum_required(VERSION 3.27)

project(PhantomDuckDB)

ph_plugin_begin(DuckDB)

if(PH_USE_CONAN)
    if(MSVC)
        # It picks std::uncaught_exceptions by __cplusplus, which MSVC reports
        # as 199711L unless told otherwise; C++20 has only that one.
        ph_conan_install(CONFIGS "duckdb/*:tools.build:cxxflags=['/Zc:__cplusplus']")
    else()
        ph_conan_install()
    endif()
endif()

# Shared, shipped beside the plugin (the bundle copies it in): see conanfile.py.
find_package(DuckDB REQUIRED CONFIG)

ph_add_plugin(DuckDB LINK duckdb)
