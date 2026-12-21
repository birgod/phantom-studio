# The Go toolchain, taken from whatever is on the machine: nothing is linked,
# the plugin drives `go` over the project's scripts.
#
# A shared library is made with cgo, so Go alone is not enough: it needs the C
# compiler `go env CC` names (gcc or clang; on Windows MinGW's, which is not the
# one the engine is built with).
#
# Sets GO_FOUND, GO_EXECUTABLE, GO_VERSION and GO_C_COMPILER.

set(GO_FOUND FALSE)

set(_go_hints "")
if(DEFINED ENV{GOROOT})
    list(APPEND _go_hints "$ENV{GOROOT}/bin")
endif()
find_program(GO_EXECUTABLE go HINTS ${_go_hints}
    PATHS /usr/local/go/bin /opt/homebrew/bin)

if(GO_EXECUTABLE)
    execute_process(COMMAND ${GO_EXECUTABLE} env GOVERSION CC
                    OUTPUT_VARIABLE _go_env
                    RESULT_VARIABLE _go_result
                    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_go_result EQUAL 0)
        string(REPLACE "\n" ";" _go_env "${_go_env}")
        list(GET _go_env 0 GO_VERSION)
        list(GET _go_env 1 _go_cc)
        # A command line, which may carry flags ("ccache gcc", "clang -m64").
        separate_arguments(_go_cc NATIVE_COMMAND "${_go_cc}")
        list(GET _go_cc 0 _go_cc)
        find_program(GO_C_COMPILER "${_go_cc}")
        if(GO_C_COMPILER)
            set(GO_FOUND TRUE)
        endif()
    endif()
endif()

if(GO_FOUND)
    message(STATUS "Go: ${GO_EXECUTABLE} (${GO_VERSION}, cgo with ${GO_C_COMPILER})")
elseif(GO_EXECUTABLE)
    message(STATUS "Go at ${GO_EXECUTABLE} has no C compiler for cgo; the Go plugin is skipped")
else()
    message(STATUS "Go not found; the Go plugin is skipped")
endif()
