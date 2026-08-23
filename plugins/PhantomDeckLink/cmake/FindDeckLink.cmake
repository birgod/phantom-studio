# Locate the Blackmagic DeckLink SDK.
#
# Lives with the plugin: the SDK is this plugin's dependency and nobody else's.
# Point DECKLINK_SDK_DIR at an unpacked copy. Absent, DECKLINK_FOUND is false
# and the plugin is not built.
#
# Unlike NDI nothing is vendored here. The SDK is only headers plus a dispatch
# source that dlopens libDeckLinkAPI.so at runtime, and that library belongs to
# Blackmagic's Desktop Video driver -- a driver is installed, not shipped
# alongside an application. So "is a DeckLink usable here" stays a runtime
# question, and the answer arrives as an empty device list.
#
# Sets: DECKLINK_FOUND, DECKLINK_INCLUDE_DIRS, DECKLINK_LIBS (a static target)

set(_DECKLINK_SEARCH_ROOTS)
if(DEFINED DECKLINK_SDK_DIR)
    list(APPEND _DECKLINK_SEARCH_ROOTS "${DECKLINK_SDK_DIR}")
endif()
if(DEFINED ENV{DECKLINK_SDK_DIR})
    list(APPEND _DECKLINK_SEARCH_ROOTS "$ENV{DECKLINK_SDK_DIR}")
endif()

if(WIN32)
    set(_DECKLINK_INCLUDE_SUFFIXES "Win/include" "include")
elseif(APPLE)
    set(_DECKLINK_INCLUDE_SUFFIXES "Mac/include" "include")
else()
    set(_DECKLINK_INCLUDE_SUFFIXES "Linux/include" "include")
endif()

find_path(DECKLINK_INCLUDE_DIR
    NAMES DeckLinkAPIVersion.h
    HINTS ${_DECKLINK_SEARCH_ROOTS}
    PATH_SUFFIXES ${_DECKLINK_INCLUDE_SUFFIXES}
)

if(DECKLINK_INCLUDE_DIR)
    set(DECKLINK_FOUND TRUE)
else()
    set(DECKLINK_FOUND FALSE)
endif()

if(DECKLINK_FOUND)
    set(DECKLINK_INCLUDE_DIRS "${DECKLINK_INCLUDE_DIR}")

    if(WIN32)
        # Windows has no dispatch source: the API is COM, and its header and
        # proxy have to be generated from the IDL by MIDL.
        find_program(MIDL_EXECUTABLE NAMES midl
            HINTS "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}"
                  "$ENV{ProgramFiles}/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}"
                  "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin"
                  "$ENV{ProgramFiles}/Windows Kits/10/bin"
            PATH_SUFFIXES x64 x86 arm64
            DOC "Microsoft Interface Definition Language compiler")
        if(NOT MIDL_EXECUTABLE)
            message(STATUS "PhantomDeckLink: midl not found (Windows SDK)")
            set(DECKLINK_FOUND FALSE)
        else()
            set(DECKLINK_MIDL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/DeckLinkAPI.h")
            set(DECKLINK_MIDL_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/DeckLinkAPI_i.c")
            add_custom_command(
                OUTPUT "${DECKLINK_MIDL_HEADER}" "${DECKLINK_MIDL_SOURCE}"
                COMMAND "${MIDL_EXECUTABLE}" /h DeckLinkAPI.h
                        "${DECKLINK_INCLUDE_DIR}/DeckLinkAPI.idl"
                WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
                DEPENDS "${DECKLINK_INCLUDE_DIR}/DeckLinkAPI.idl"
                VERBATIM)
            set_source_files_properties(
                "${DECKLINK_MIDL_HEADER}" "${DECKLINK_MIDL_SOURCE}"
                PROPERTIES GENERATED TRUE)
            # The generated header shadows the SDK's, so it comes first.
            set(DECKLINK_INCLUDE_DIRS
                "${CMAKE_CURRENT_BINARY_DIR}" "${DECKLINK_INCLUDE_DIR}")
            set(DECKLINK_SOURCES "${DECKLINK_MIDL_SOURCE}")
        endif()
    else()
        set(DECKLINK_SOURCES "${DECKLINK_INCLUDE_DIR}/DeckLinkAPIDispatch.cpp")
    endif()
endif()

if(DECKLINK_FOUND AND NOT TARGET DeckLink)
    add_library(DeckLink STATIC ${DECKLINK_SOURCES})
    target_include_directories(DeckLink PUBLIC ${DECKLINK_INCLUDE_DIRS})
    set_target_properties(DeckLink PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(WIN32)
        set_target_properties(DeckLink PROPERTIES LINKER_LANGUAGE C)
        target_link_libraries(DeckLink PUBLIC ole32 oleaut32)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(DeckLink PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
        if(APPLE)
            find_library(DECKLINK_COREFOUNDATION CoreFoundation REQUIRED)
            target_link_libraries(DeckLink PUBLIC "${DECKLINK_COREFOUNDATION}")
        endif()
    endif()
    set(DECKLINK_LIBS DeckLink)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(DeckLink
    REQUIRED_VARS DECKLINK_INCLUDE_DIR DECKLINK_FOUND)
mark_as_advanced(DECKLINK_INCLUDE_DIR)
