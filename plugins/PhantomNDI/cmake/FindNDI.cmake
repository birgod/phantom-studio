# Locate the NDI SDK.
#
# Lives with the plugin rather than in the tree's cmake/Modules: the SDK is this
# plugin's dependency and nobody else's, so removing the plugin removes the
# search for it too.
#
# Point NDI_SDK_DIR at an installed copy (or install the system package).
# Absent, NDI_FOUND is false and the plugin is not built -- nothing else in the
# tree changes.
#
# Sets: NDI_FOUND, NDI_INCLUDE_DIR, NDI_LIBRARY_DIR, NDI_LIBS, NDI_LIBRARY,
#       and on Windows NDI_RUNTIME_DIR (where the DLL is)

if(NOT DEFINED NDI_SDK_DIR AND DEFINED ENV{NDI_SDK_DIR})
    set(NDI_SDK_DIR $ENV{NDI_SDK_DIR})
endif()

if(WIN32)
    if(DEFINED NDI_SDK_DIR)
        set(NDI_FOUND TRUE)
        set(NDI_DIR ${NDI_SDK_DIR})
        string(REPLACE "\\" "/" NDI_DIR "${NDI_DIR}")
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(NDI_ARCH "x86")
        else()
            set(NDI_ARCH "x64")
        endif()
        set(NDI_INCLUDE_DIR "${NDI_DIR}/Include")
        set(NDI_LIBRARY_DIR "${NDI_DIR}/Lib/${NDI_ARCH}")
        # The import library is under Lib; the DLL it names, and the licence
        # text that goes with it, are under Bin.
        set(NDI_RUNTIME_DIR "${NDI_DIR}/Bin/${NDI_ARCH}")
        set(NDI_LIBS "Processing.NDI.Lib.${NDI_ARCH}")
    else()
        set(NDI_FOUND FALSE)
    endif()
elseif(APPLE)
    if(NOT DEFINED NDI_SDK_DIR AND EXISTS "/Library/NDI SDK for Apple/include/Processing.NDI.Lib.h")
        set(NDI_SDK_DIR "/Library/NDI SDK for Apple")
    endif()
    if(DEFINED NDI_SDK_DIR AND EXISTS "${NDI_SDK_DIR}/include/Processing.NDI.Lib.h")
        set(NDI_FOUND TRUE)
        set(NDI_DIR ${NDI_SDK_DIR})
        set(NDI_INCLUDE_DIR "${NDI_DIR}/include")
        set(NDI_LIBRARY_DIR "${NDI_DIR}/lib/macOS")
        # A name: find_library finds nothing by a full path.
        set(NDI_LIBS "ndi")
    else()
        set(NDI_FOUND FALSE)
    endif()
elseif(UNIX)
    if(DEFINED NDI_SDK_DIR AND EXISTS "${NDI_SDK_DIR}/include/Processing.NDI.Lib.h")
        set(NDI_FOUND TRUE)
        set(NDI_DIR ${NDI_SDK_DIR})
        if(NOT NDI_ARCH)
            if(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
                set(NDI_ARCH "aarch64-rpi4-linux-gnueabi")
            elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
                set(NDI_ARCH "arm-rpi4-linux-gnueabihf")
            elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
                set(NDI_ARCH "i686-linux-gnu")
            else()
                set(NDI_ARCH "x86_64-linux-gnu")
            endif()
        endif()
        set(NDI_INCLUDE_DIR "${NDI_DIR}/include")
        set(NDI_LIBRARY_DIR "${NDI_DIR}/lib/${NDI_ARCH}")
        set(NDI_LIBS "ndi")
    elseif(EXISTS "/usr/include/Processing.NDI.Lib.h")
        set(NDI_FOUND TRUE)
        set(NDI_DIR "/usr")
        set(NDI_INCLUDE_DIR "${NDI_DIR}/include")
        set(NDI_LIBRARY_DIR "${NDI_DIR}/lib")
        set(NDI_LIBS "ndi")
    else()
        set(NDI_FOUND FALSE)
    endif()
endif()

# The library the plugin links, by full path. It is resolved here rather than
# left to the linker's search so that the bundler copies *this* one next to the
# plugin -- a system copy under /usr/lib is excluded from vendoring, and the
# bundle has to be complete on its own.
if(NDI_FOUND)
    find_library(NDI_LIBRARY
        NAMES ${NDI_LIBS}
        HINTS ${NDI_LIBRARY_DIR}
        NO_DEFAULT_PATH
    )
    if(NOT NDI_LIBRARY)
        find_library(NDI_LIBRARY NAMES ${NDI_LIBS} HINTS ${NDI_LIBRARY_DIR})
    endif()
    if(NOT NDI_LIBRARY)
        set(NDI_FOUND FALSE)
    endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(NDI DEFAULT_MSG NDI_INCLUDE_DIR NDI_LIBRARY)
