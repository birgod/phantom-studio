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

# The host pack of the machine being built for: an SDK on Windows carries the
# x64, x86 and arm64 packs side by side, and linking another one's libnethost
# leaves get_hostfxr_path unresolved.
if(WIN32)
    set(_dotnet_os win)
elseif(APPLE)
    set(_dotnet_os osx)
else()
    set(_dotnet_os linux)
endif()
set(_dotnet_processor "${CMAKE_SYSTEM_PROCESSOR}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    list(GET CMAKE_OSX_ARCHITECTURES 0 _dotnet_processor)
endif()
string(TOLOWER "${_dotnet_processor}" _dotnet_processor)
if(_dotnet_processor MATCHES "^(arm64|aarch64)$")
    set(_dotnet_arch arm64)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(_dotnet_arch x86)
else()
    set(_dotnet_arch x64)
endif()
set(_dotnet_rid "${_dotnet_os}-${_dotnet_arch}")

# A distribution's own build of .NET names its packs for the distribution
# (Arch: arch-x64), so on Linux one of those does when the portable one is
# not there.
set(_dotnet_pack_rids "${_dotnet_rid}")
if(_dotnet_os STREQUAL "linux")
    list(APPEND _dotnet_pack_rids "*-${_dotnet_arch}")
endif()

foreach(_root IN LISTS _dotnet_roots)
    foreach(_pack_rid IN LISTS _dotnet_pack_rids)
        file(GLOB _host_packs
             "${_root}/packs/Microsoft.NETCore.App.Host.${_pack_rid}/*")
        # Newest version first: the target framework is the latest, so the host
        # pack should match it.
        list(SORT _host_packs COMPARE NATURAL)
        list(REVERSE _host_packs)
        foreach(_pack IN LISTS _host_packs)
            file(GLOB _native "${_pack}/runtimes/${_pack_rid}/native")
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
        break()
    endif()
endforeach()

if(DOTNET_HOST_FOUND)
    message(STATUS "DotNet hosting API: ${DOTNET_HOST_INCLUDE_DIR} "
                   "(${DOTNET_HOST_VERSION})")
else()
    message(STATUS "DotNet hosting API for ${_dotnet_rid} not found; the "
                   "DotNet plugin is skipped")
endif()
