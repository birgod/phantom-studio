cmake_minimum_required(VERSION 3.27)

project(PhantomOrbbec CXX)

ph_plugin_begin(Orbbec)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(orbbecsdk REQUIRED CONFIG)

# The SDK's library is vendored beside the module like any linked dependency.
ph_add_plugin(Orbbec
    LINK orbbecsdk::orbbecsdk
    RUNTIME_DIRS "${ORBBECSDK_EXTENSIONS_DIR}/..")

if(WIN32)
    target_compile_definitions(PhantomOrbbec PRIVATE NOMINMAX)
endif()

# Its extensions (the Femto depth engine, private filters, the frame
# processor) are loaded by the SDK from "extensions/" beside its own library,
# which the bundle puts beside the module. After the bundle step, which only
# clears files: the directory stays and is refreshed.
add_custom_command(TARGET PhantomOrbbec POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${ORBBECSDK_EXTENSIONS_DIR}"
        "$<TARGET_FILE_DIR:PhantomOrbbec>/extensions"
    COMMENT "Bundling the Orbbec SDK extensions"
    VERBATIM)

# Linux: without these udev rules only root can open the cameras.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${ORBBECSDK_UDEV_RULES}")
    add_custom_command(TARGET PhantomOrbbec POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
            "${ORBBECSDK_UDEV_RULES}"
            "${PH_PLUGIN_DIR}/Orbbec/resources/99-obsensor-libusb.rules"
        VERBATIM)
endif()
