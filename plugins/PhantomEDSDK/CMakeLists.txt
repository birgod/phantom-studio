cmake_minimum_required(VERSION 3.27)

project(PhantomEDSDK CXX)

ph_plugin_begin(EDSDK)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/PhFindEdsdk.cmake)

if(NOT EDSDK_INCLUDE_DIR)
    message(STATUS "PhantomEDSDK: Canon's EDSDK was not found; set EDSDK_DIR")
    return()
endif()

add_library(PhEdsdkHeaders INTERFACE)
target_include_directories(PhEdsdkHeaders INTERFACE "${EDSDK_INCLUDE_DIR}")
if(APPLE)
    target_compile_definitions(PhEdsdkHeaders INTERFACE __MACOS__)
elseif(NOT WIN32)
    target_compile_definitions(PhEdsdkHeaders INTERFACE TARGET_OS_LINUX=1)
endif()

# A machine with the headers and no library for itself (Linux x64, as of 13.17:
# Canon's Linux build is ARM only) cannot make the module. What the module does
# with the SDK is still tested here, against a fake of the SDK's C API.
if(NOT EDSDK_LIBRARY)
    message(STATUS "PhantomEDSDK: no EDSDK library for this machine in "
                   "${EDSDK_DIR}; building only the test")
    if(PH_ENABLE_TESTING)
        add_subdirectory(test)
    endif()
    set_property(GLOBAL APPEND PROPERTY PH_TESTS_ONLY_PLUGINS EDSDK)
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

add_library(PhEdsdkLibrary SHARED IMPORTED)
if(WIN32)
    set_target_properties(PhEdsdkLibrary PROPERTIES
        IMPORTED_LOCATION "${EDSDK_RUNTIME_DIRS}/EDSDK.dll"
        IMPORTED_IMPLIB "${EDSDK_LIBRARY}")
elseif(APPLE)
    set_target_properties(PhEdsdkLibrary PROPERTIES
        IMPORTED_LOCATION "${EDSDK_LIBRARY}/EDSDK")
else()
    # ⚠️ Canon's .so has no SONAME: linked by path, the module's NEEDED would be
    # this machine's path, and the bundler refuses a path.
    set_target_properties(PhEdsdkLibrary PROPERTIES
        IMPORTED_LOCATION "${EDSDK_LIBRARY}"
        IMPORTED_NO_SONAME TRUE)
endif()

set(PH_EDSDK_LINK PhEdsdkLibrary PhEdsdkHeaders)
if(WIN32)
    list(APPEND PH_EDSDK_LINK ole32 user32)
elseif(NOT APPLE)
    # libEDSDK.so asks for libusb-1.0.so.0 and has no rpath to find a shipped one:
    # the module maps it first, though it calls nothing in it.
    find_package(libusb REQUIRED CONFIG)
    list(APPEND PH_EDSDK_LINK -Wl,--no-as-needed libusb::libusb -Wl,--as-needed)
endif()

ph_add_plugin(EDSDK
    LINK ${PH_EDSDK_LINK}
    RUNTIME_DIRS ${EDSDK_RUNTIME_DIRS}
    RUNTIME_FILES ${EDSDK_RUNTIME_FILES})

if(WIN32)
    target_compile_definitions(PhantomEDSDK PRIVATE NOMINMAX)
endif()

# macOS: a framework is a folder, which the bundler does not copy. Beside the
# module; the module's rpath finds it there.
if(APPLE)
    add_custom_command(TARGET PhantomEDSDK POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${EDSDK_LIBRARY}" "$<TARGET_FILE_DIR:PhantomEDSDK>/EDSDK.framework"
        VERBATIM)
endif()
