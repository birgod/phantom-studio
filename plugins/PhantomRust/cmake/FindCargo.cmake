# The Rust toolchain, taken from whatever is on the machine.
#
# Nothing is vendored and nothing is linked: this plugin never compiles Rust
# into itself, it drives `cargo` over the project's scripts the way the DotNet
# plugin drives `dotnet`. So the only question is whether a usable cargo exists,
# and the plugin simply does not build when one does not.
#
# Sets CARGO_FOUND, CARGO_EXECUTABLE and CARGO_VERSION.

set(CARGO_FOUND FALSE)

# CARGO_HOME wins, then a rustup install, then PATH: someone who set the
# variable meant it.
set(_cargo_hints "")
if(DEFINED ENV{CARGO_HOME})
    list(APPEND _cargo_hints "$ENV{CARGO_HOME}/bin")
endif()
list(APPEND _cargo_hints "$ENV{HOME}/.cargo/bin")

find_program(CARGO_EXECUTABLE cargo HINTS ${_cargo_hints})

if(CARGO_EXECUTABLE)
    # rustup ships a `cargo` shim that exits non-zero until a default toolchain
    # is set, so finding the file is not the same as having a toolchain. Asking
    # for the version is the cheapest way to tell the difference, and getting
    # this wrong would mean every script build failing with rustup's own error
    # rather than the plugin quietly staying off.
    execute_process(COMMAND ${CARGO_EXECUTABLE} --version
                    OUTPUT_VARIABLE _cargo_version
                    ERROR_VARIABLE _cargo_error
                    RESULT_VARIABLE _cargo_result
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_cargo_result EQUAL 0)
        set(CARGO_VERSION "${_cargo_version}")
        set(CARGO_FOUND TRUE)
    else()
        # The shim is there but has nothing to point at. Rather than leaving the
        # plugin out over a setting the user may not even want -- `rustup
        # default` is global, and a project should not need it -- take an
        # installed toolchain directly. The build passes RUSTC alongside, so a
        # toolchain's cargo and its rustc stay a pair.
        message(STATUS "cargo at ${CARGO_EXECUTABLE} has no default toolchain; "
                       "looking for an installed one")
        file(GLOB _toolchains "$ENV{HOME}/.rustup/toolchains/*/bin/cargo")
        # Newest first, and a stable release ahead of a nightly of the same age:
        # scripts are ordinary code and should build on the ordinary compiler.
        list(SORT _toolchains COMPARE NATURAL)
        list(REVERSE _toolchains)
        foreach(_candidate IN LISTS _toolchains)
            if(_candidate MATCHES "/stable-")
                list(PREPEND _toolchains "${_candidate}")
            endif()
        endforeach()
        foreach(_candidate IN LISTS _toolchains)
            execute_process(COMMAND ${_candidate} --version
                            OUTPUT_VARIABLE _cargo_version
                            RESULT_VARIABLE _cargo_result
                            ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(_cargo_result EQUAL 0)
                set(CARGO_EXECUTABLE "${_candidate}" CACHE FILEPATH
                    "Cargo used to build the project's Rust scripts" FORCE)
                set(CARGO_VERSION "${_cargo_version}")
                set(CARGO_FOUND TRUE)
                break()
            endif()
        endforeach()
    endif()
endif()

if(CARGO_FOUND)
    message(STATUS "Cargo: ${CARGO_EXECUTABLE} (${CARGO_VERSION})")
else()
    message(STATUS "Cargo not found; the Rust plugin is skipped")
endif()
