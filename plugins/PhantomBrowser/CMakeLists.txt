cmake_minimum_required(VERSION 3.27)

project(PhantomBrowser CXX)

ph_plugin_begin(Browser)

if(PH_USE_CONAN)
    ph_conan_install()
endif()
find_package(cef CONFIG REQUIRED)

# The module uses only the engine; Chromium is in the program below.
ph_add_plugin(Browser NO_VENDOR_DEPS)

# The program pages run in, with all of Chromium beside it, in runtime/<tag>/ of
# the bundle. Without the engine, but for the shared memory both sides open.
ph_platform_tag(PH_BROWSER_PLATFORM)
set(PH_BROWSER_RUNTIME "${PH_PLUGIN_DIR}/Browser/runtime/${PH_BROWSER_PLATFORM}")
set(PH_BROWSER_SOURCES
    helper/PhBrowserHelper.cpp
    helper/PhHelperChannel.cpp
    helper/PhHelperInput.cpp
    helper/PhHelperPage.cpp
    helper/PhHelperScripts.cpp
    helper/PhProjectFiles.cpp
    ${CMAKE_SOURCE_DIR}/engine/src/os/PhSharedMemory.cpp
)

function(ph_browser_program TARGET)
    target_compile_features(${TARGET} PRIVATE cxx_std_20)
    target_include_directories(${TARGET} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/helper ${CMAKE_SOURCE_DIR}/engine/src)
    target_link_libraries(${TARGET} PRIVATE cef::cef)
    if(WIN32)
        target_compile_definitions(${TARGET} PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE CEF_USE_BOOTSTRAP)
    endif()
endfunction()

if(WIN32)
    # CEF's bootstrap.exe under the program's name, which has the sandbox, and
    # the program as the library it calls.
    add_library(PhBrowserHelper MODULE
        ${PH_BROWSER_SOURCES} helper/PhHelperWindows.cpp)
    ph_browser_program(PhBrowserHelper)
    # Loaded once the sandbox is set up, as CEF asks for.
    target_link_options(PhBrowserHelper PRIVATE /DELAYLOAD:libcef.dll)
    set_target_properties(PhBrowserHelper PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BROWSER_RUNTIME}"
        PDB_OUTPUT_DIRECTORY "${PH_BROWSER_RUNTIME}")
    add_custom_command(TARGET PhBrowserHelper POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CEF_BOOTSTRAP}" "${PH_BROWSER_RUNTIME}/PhBrowserHelper.exe"
        VERBATIM)
elseif(APPLE)
    # An application, as Chromium wants one there: the framework in its
    # Frameworks folder, and its own processes as applications beside that, one
    # for each set of rights.
    # Its .mm files are C++ to CMake, as all others here are: a language enabled
    # in one folder takes theirs over too, and is not there for them.
    set(PH_BROWSER_NAME "PhBrowserHelper")
    set(PH_BROWSER_BUNDLE_ID "com.birgod.phantomstudio.browser")
    set(PH_BROWSER_APP "${PH_BROWSER_RUNTIME}/PhBrowserHelper.app")
    configure_file(helper/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
    add_executable(PhBrowserHelper MACOSX_BUNDLE
        ${PH_BROWSER_SOURCES} helper/PhHelperMac.mm)
    ph_browser_program(PhBrowserHelper)
    set_target_properties(PhBrowserHelper PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BROWSER_RUNTIME}")
    foreach(KIND "" "Alerts" "GPU" "Plugin" "Renderer")
        string(TOLOWER "${KIND}" SUFFIX)
        set(PH_BROWSER_NAME "PhBrowserHelper Helper")
        set(PH_BROWSER_BUNDLE_ID "com.birgod.phantomstudio.browser.helper")
        if(KIND)
            string(APPEND PH_BROWSER_NAME " (${KIND})")
            string(APPEND PH_BROWSER_BUNDLE_ID ".${SUFFIX}")
        endif()
        set(PH_BROWSER_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info${KIND}Helper.plist")
        configure_file(helper/Info.plist.in "${PH_BROWSER_PLIST}" @ONLY)
        set(HELPER PhBrowserHelper${KIND}Process)
        add_executable(${HELPER} MACOSX_BUNDLE
            helper/PhHelperMac.mm helper/PhHelperScripts.cpp)
        ph_browser_program(${HELPER})
        target_compile_definitions(${HELPER} PRIVATE PH_BROWSER_SUBPROCESS)
        set_target_properties(${HELPER} PROPERTIES
            OUTPUT_NAME "${PH_BROWSER_NAME}"
            MACOSX_BUNDLE_INFO_PLIST "${PH_BROWSER_PLIST}"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/helpers")
        add_dependencies(PhBrowserHelper ${HELPER})
        add_custom_command(TARGET PhBrowserHelper POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_BINARY_DIR}/helpers/${PH_BROWSER_NAME}.app"
                "${PH_BROWSER_APP}/Contents/Frameworks/${PH_BROWSER_NAME}.app"
            VERBATIM)
    endforeach()
else()
    add_executable(PhBrowserHelper
        ${PH_BROWSER_SOURCES} helper/PhHelperLinux.cpp)
    ph_browser_program(PhBrowserHelper)
    # libcef names libraries of the system that this program itself does not.
    target_link_options(PhBrowserHelper PRIVATE -Wl,--allow-shlib-undefined)
    set_target_properties(PhBrowserHelper PROPERTIES
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BROWSER_RUNTIME}")
endif()

if(APPLE)
    set(PH_BROWSER_CEF "${PH_BROWSER_APP}/Contents/Frameworks")
else()
    set(PH_BROWSER_CEF "${PH_BROWSER_RUNTIME}")
endif()
add_custom_command(TARGET PhBrowserHelper POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
        "${CEF_RUNTIME_DIR}" "${PH_BROWSER_CEF}"
    COMMENT "Carrying Chromium in the Browser bundle"
    VERBATIM)
add_dependencies(PhantomBrowser PhBrowserHelper)
