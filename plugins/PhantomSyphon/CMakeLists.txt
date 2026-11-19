cmake_minimum_required(VERSION 3.27)

project(PhantomSyphon CXX)

ph_plugin_begin(Syphon)

# Syphon shares IOSurfaces between processes, so there is nothing to build
# anywhere but macOS.
if(NOT APPLE)
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The framework's core -- servers, clients, the directory and the messaging
# between them -- compiled in rather than shipped as Syphon.framework, which
# only Xcode builds. Its OpenGL and Metal halves are left out: both only copy
# a texture into or out of the IOSurface, and here the engine draws into and
# samples the IOSurface itself (see PhSyphonSurface). Its classes carry this
# plugin's own names (see conanfile.py).
find_package(syphon CONFIG REQUIRED)

ph_add_plugin(Syphon LINK syphon::syphon)

# The sources that speak to Syphon and IOSurface are Objective-C++, compiled
# from .cpp the way the editor's Metal code is.
set(SYPHON_OBJCXX_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhSyphonOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhSyphonReceiver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhSyphonServers.cpp
)
set_source_files_properties(${SYPHON_OBJCXX_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

# The licence of the framework compiled into the plugin travels with it.
# Linked statically, it is not among the libraries the bundler vendors (and
# takes the licences of), so it is copied by hand. Conan names its folders per
# configuration; the plugin needs only one.
foreach(CONFIG RELEASE RELWITHDEBINFO MINSIZEREL DEBUG)
    if(NOT SYPHON_PACKAGE_DIR AND syphon_PACKAGE_FOLDER_${CONFIG})
        set(SYPHON_PACKAGE_DIR "${syphon_PACKAGE_FOLDER_${CONFIG}}")
    endif()
endforeach()
add_custom_command(TARGET PhantomSyphon POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${PH_PLUGIN_DIR}/Syphon/licenses/third_party/syphon"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SYPHON_PACKAGE_DIR}/licenses/License.txt"
        "${PH_PLUGIN_DIR}/Syphon/licenses/third_party/syphon/LICENSE"
    VERBATIM
)
