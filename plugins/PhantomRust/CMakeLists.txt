cmake_minimum_required(VERSION 3.16)

project(PhantomRust)

ph_plugin_begin(Rust)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(FindCargo)

if(NOT CARGO_FOUND)
    message(STATUS "PhantomRust: no usable cargo, skipping")
    return()
endif()

ph_add_plugin(Rust)

# Which cargo builds the project's scripts, and where the crates a script
# depends on live, so the plugin finds both at runtime without searching again.
target_compile_definitions(PhantomRust
    PRIVATE PH_CARGO="${CARGO_EXECUTABLE}"
            PH_RUST_CRATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/crate")
