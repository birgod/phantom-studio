cmake_minimum_required(VERSION 3.16)

project(PhantomSyphon CXX)

ph_plugin_begin(Syphon)

# Syphon shares IOSurfaces between processes, so there is nothing to build
# anywhere but macOS.
if(NOT APPLE)
    return()
endif()

set(SYPHON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/Syphon-Framework")
if(NOT EXISTS "${SYPHON_DIR}/SyphonServerBase.m")
    message(STATUS "PhantomSyphon: Syphon-Framework submodule missing, skipping "
                   "(git submodule update --init plugins/PhantomSyphon/3rdparty/Syphon-Framework)")
    return()
endif()

# The framework's core -- servers, clients, the directory and the messaging
# between them -- compiled in rather than shipped as Syphon.framework, which
# only Xcode builds. Its OpenGL and Metal halves are left out: both only copy
# a texture into or out of the IOSurface, and here the engine draws into and
# samples the IOSurface itself (see PhSyphonSurface).
set(SYPHON_SOURCES
    ${SYPHON_DIR}/SyphonCFMessageReceiver.m
    ${SYPHON_DIR}/SyphonCFMessageSender.m
    ${SYPHON_DIR}/SyphonClientBase.m
    ${SYPHON_DIR}/SyphonClientConnectionManager.m
    ${SYPHON_DIR}/SyphonMessageQueue.m
    ${SYPHON_DIR}/SyphonMessageReceiver.m
    ${SYPHON_DIR}/SyphonMessageSender.m
    ${SYPHON_DIR}/SyphonMessaging.m
    ${SYPHON_DIR}/SyphonPrivate.m
    ${SYPHON_DIR}/SyphonServerBase.m
    ${SYPHON_DIR}/SyphonServerConnectionManager.m
    ${SYPHON_DIR}/SyphonServerDirectory.m
    ${SYPHON_DIR}/SyphonDispatch.c
)
# Objective-C with ARC, as the framework's own project builds it, without
# enabling OBJC as a language for the whole build.
set_source_files_properties(${SYPHON_SOURCES} PROPERTIES
    LANGUAGE C
    COMPILE_OPTIONS "-xobjective-c;-fobjc-arc")
set_source_files_properties(${SYPHON_DIR}/SyphonDispatch.c PROPERTIES
    COMPILE_OPTIONS "")

# Its public headers name each other as <Syphon/...>, the way a framework is
# included; a directory of that name stands in for one.
set(SYPHON_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/syphon-include")
file(GLOB SYPHON_HEADERS "${SYPHON_DIR}/*.h")
file(COPY ${SYPHON_HEADERS} DESTINATION "${SYPHON_INCLUDE_DIR}/Syphon")

add_library(PhSyphonCore STATIC ${SYPHON_SOURCES})
target_include_directories(PhSyphonCore PUBLIC
    ${SYPHON_DIR}
    ${SYPHON_INCLUDE_DIR}
)
target_compile_options(PhSyphonCore PRIVATE
    "SHELL:-include ${SYPHON_DIR}/Syphon_Prefix.pch"
    # Third-party code: its warnings are not ours to fix.
    -w
)
# Objective-C classes are one namespace per process, whatever image they are
# in. Another copy of Syphon loaded beside this one -- Syphon.framework in a
# host, another plugin -- would make the runtime pick one class of each name
# for both, so these are this plugin's own names. Public, so that the plugin
# and its test name the same classes.
target_compile_definitions(PhSyphonCore PUBLIC
    SyphonCFMessageReceiver=PhSyphonCFMessageReceiver
    SyphonCFMessageSender=PhSyphonCFMessageSender
    SyphonClientBase=PhSyphonClientBase
    SyphonClientConnectionManager=PhSyphonClientConnectionManager
    SyphonMessageQueue=PhSyphonMessageQueue
    SyphonMessageReceiver=PhSyphonMessageReceiver
    SyphonMessageSender=PhSyphonMessageSender
    SyphonServerBase=PhSyphonServerBase
    SyphonServerConnectionManager=PhSyphonServerConnectionManager
    SyphonServerDirectory=PhSyphonServerDirectory
)
set_target_properties(PhSyphonCore PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(PhSyphonCore PUBLIC
    "-framework Foundation"
    "-framework Cocoa"
    "-framework IOSurface"
    "-framework CoreVideo"
)

ph_add_plugin(Syphon LINK PhSyphonCore)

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
add_custom_command(TARGET PhantomSyphon POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${PH_PLUGIN_DIR}/Syphon/licenses/third_party/syphon"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SYPHON_DIR}/License.txt"
        "${PH_PLUGIN_DIR}/Syphon/licenses/third_party/syphon/LICENSE"
    VERBATIM
)
