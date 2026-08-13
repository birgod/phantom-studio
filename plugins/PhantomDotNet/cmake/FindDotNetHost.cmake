# The .NET hosting API, located in a local SDK install.
#
# There is no conan package for this: the headers and libnethost ship inside the
# SDK's host pack. Rather than vendoring them, the plugin uses whatever is on
# the machine -- and simply does not build when nothing is, which is why it is
# opt-in.
#
# Sets DOTNET_HOST_FOUND, DOTNET_HOST_INCLUDE_DIR, DOTNET_HOST_LIBRARY and
# DOTNET_HOST_VERSION.

set(DOTNET_HOST_FOUND FALSE)

# SDK updates replace versioned host-pack directories. Do not let an earlier
# configure keep a removed libnethost path in CMake's find_library cache.
unset(DOTNET_HOST_LIBRARY CACHE)

# DOTNET_ROOT wins: someone who set it means it.
set(_dotnet_roots "")
if(DEFINED ENV{DOTNET_ROOT})
    list(APPEND _dotnet_roots "$ENV{DOTNET_ROOT}")
endif()

# Then whatever the CLI reports, so a non-standard install is found without
# anyone having to say where it is.
find_program(DOTNET_EXECUTABLE dotnet)
if(DOTNET_EXECUTABLE)
    execute_process(COMMAND ${DOTNET_EXECUTABLE} --list-sdks
                    OUTPUT_VARIABLE _sdk_list
                    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    # "10.0.110 [/usr/share/dotnet/sdk]" -> /usr/share/dotnet
    string(REGEX MATCHALL "\\[([^]]+)\\]" _sdk_paths "${_sdk_list}")
    foreach(_entry IN LISTS _sdk_paths)
        string(REGEX REPLACE "^\\[(.*)\\]$" "\\1" _entry "${_entry}")
        get_filename_component(_entry "${_entry}" DIRECTORY)
        list(APPEND _dotnet_roots "${_entry}")
    endforeach()
endif()

list(APPEND _dotnet_roots /usr/share/dotnet /usr/local/share/dotnet
                          "$ENV{HOME}/.dotnet")
list(REMOVE_DUPLICATES _dotnet_roots)

foreach(_root IN LISTS _dotnet_roots)
    file(GLOB _host_packs "${_root}/packs/Microsoft.NETCore.App.Host.*/*")
    # Newest version first: the target framework is the latest, so the host
    # pack should match it.
    list(SORT _host_packs COMPARE NATURAL)
    list(REVERSE _host_packs)
    foreach(_pack IN LISTS _host_packs)
        file(GLOB _native "${_pack}/runtimes/*/native")
        foreach(_dir IN LISTS _native)
            if(EXISTS "${_dir}/nethost.h" AND EXISTS "${_dir}/hostfxr.h")
                find_library(DOTNET_HOST_LIBRARY nethost PATHS "${_dir}"
                             NO_DEFAULT_PATH)
                if(DOTNET_HOST_LIBRARY)
                    set(DOTNET_HOST_INCLUDE_DIR "${_dir}")
                    get_filename_component(DOTNET_HOST_VERSION "${_pack}" NAME)
                    set(DOTNET_HOST_FOUND TRUE)
                    break()
                endif()
            endif()
        endforeach()
        if(DOTNET_HOST_FOUND)
            break()
        endif()
    endforeach()
    if(DOTNET_HOST_FOUND)
        break()
    endif()
endforeach()

if(DOTNET_HOST_FOUND)
    message(STATUS "DotNet hosting API: ${DOTNET_HOST_INCLUDE_DIR} "
                   "(${DOTNET_HOST_VERSION})")
else()
    message(STATUS "DotNet hosting API not found; the DotNet plugin is skipped")
endif()
