cmake_minimum_required(VERSION 3.27)

project(PhantomRust)

ph_plugin_begin(Rust)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(FindCargo)

if(NOT CARGO_FOUND)
    message(STATUS "PhantomRust: no usable cargo, skipping")
    return()
endif()

# The crates a script depends on ship with the plugin: `phantom` (the runtime)
# and `phantom-macro`. Without them a shipped build has a cargo manifest naming
# a path that only ever existed on the build machine.
ph_add_plugin(Rust PAYLOADS crate)

# Which cargo builds the project's scripts, and where the crates a script
# depends on live, so the plugin finds both at runtime without searching again.
target_compile_definitions(PhantomRust
    PRIVATE PH_CARGO="${CARGO_EXECUTABLE}"
            PH_RUST_CRATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/crate")
