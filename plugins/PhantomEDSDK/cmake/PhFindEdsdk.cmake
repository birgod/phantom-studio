# Canon's EDSDK, from Canon's developer programme: not on any package manager.
# Nothing of it is in this repository. EDSDK_DIR (a CMake or an environment
# variable) is the folder with Windows/ Linux/ Macintosh/ in it, or one of those.
#
# ⚠️ Included, not find_package(EDSDK): conan's toolchain prefers config mode, and
# config mode takes EDSDK_DIR for where a config file is and overwrites it with
# NOTFOUND when there is none.
#
# Sets EDSDK_INCLUDE_DIR, and when there is a library for this machine:
#   EDSDK_LIBRARY        what to link (a .so, an import library, a framework)
#   EDSDK_RUNTIME_DIRS   where its DLLs are, Windows
#   EDSDK_RUNTIME_FILES  what it opens itself, Windows (EdsImage.dll)

if(NOT EDSDK_DIR AND DEFINED ENV{EDSDK_DIR})
    set(EDSDK_DIR "$ENV{EDSDK_DIR}")
endif()
set(EDSDK_DIR "${EDSDK_DIR}" CACHE PATH "Canon's EDSDK")

if(WIN32)
    set(_edsdk_platform Windows)
elseif(APPLE)
    set(_edsdk_platform Macintosh)
else()
    set(_edsdk_platform Linux)
endif()

unset(EDSDK_INCLUDE_DIR CACHE)
set(_edsdk_roots)
set(_edsdk_header_roots)
if(EDSDK_DIR)
    list(APPEND _edsdk_roots "${EDSDK_DIR}/${_edsdk_platform}" "${EDSDK_DIR}")
    # The headers are the same on every platform, so a Linux machine with only
    # the Windows SDK can still compile against them.
    list(APPEND _edsdk_header_roots ${_edsdk_roots}
         "${EDSDK_DIR}/Windows" "${EDSDK_DIR}/Linux" "${EDSDK_DIR}/Macintosh")
endif()

find_path(EDSDK_INCLUDE_DIR EDSDK.h
    PATHS ${_edsdk_header_roots}
    PATH_SUFFIXES EDSDK/Header
    NO_DEFAULT_PATH)

unset(EDSDK_LIBRARY CACHE)
set(EDSDK_RUNTIME_DIRS)
set(EDSDK_RUNTIME_FILES)
if(_edsdk_roots)
    if(WIN32)
        find_library(EDSDK_LIBRARY EDSDK
            PATHS ${_edsdk_roots}
            PATH_SUFFIXES EDSDK_64/Library
            NO_DEFAULT_PATH)
        foreach(_root ${_edsdk_roots})
            if(EXISTS "${_root}/EDSDK_64/Dll/EDSDK.dll")
                set(EDSDK_RUNTIME_DIRS "${_root}/EDSDK_64/Dll")
                set(EDSDK_RUNTIME_FILES "${_root}/EDSDK_64/Dll/EdsImage.dll")
            endif()
        endforeach()
    elseif(APPLE)
        find_library(EDSDK_LIBRARY EDSDK
            PATHS ${_edsdk_roots}
            PATH_SUFFIXES EDSDK/Framework
            NO_DEFAULT_PATH)
    else()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            set(_edsdk_arch ARM64)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm")
            set(_edsdk_arch ARM32)
        else()
            # 13.17 has no such folder: Canon shipped ARM only. A later SDK's name
            # for it is a guess.
            set(_edsdk_arch x64 X64 x86_64 x86-64 AMD64 amd64)
        endif()
        foreach(_arch ${_edsdk_arch})
            list(APPEND _edsdk_suffixes "EDSDK/Library/${_arch}")
        endforeach()
        find_library(EDSDK_LIBRARY EDSDK
            PATHS ${_edsdk_roots}
            PATH_SUFFIXES ${_edsdk_suffixes}
            NO_DEFAULT_PATH)
    endif()
endif()
mark_as_advanced(EDSDK_INCLUDE_DIR EDSDK_LIBRARY)
