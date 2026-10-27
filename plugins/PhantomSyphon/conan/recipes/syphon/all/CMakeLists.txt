cmake_minimum_required(VERSION 3.16)
project(syphon C OBJC)

# Syphon builds only as Syphon.framework, from its Xcode project. This builds
# the framework's core -- servers, clients, the directory and the messaging
# between them. Its OpenGL and Metal halves are left out: both only copy a
# texture into or out of the IOSurface. SYPHON_SRC_DIR is the unpacked source;
# this file sits above it.
add_library(syphon
    ${SYPHON_SRC_DIR}/SyphonCFMessageReceiver.m
    ${SYPHON_SRC_DIR}/SyphonCFMessageSender.m
    ${SYPHON_SRC_DIR}/SyphonClientBase.m
    ${SYPHON_SRC_DIR}/SyphonClientConnectionManager.m
    ${SYPHON_SRC_DIR}/SyphonMessageQueue.m
    ${SYPHON_SRC_DIR}/SyphonMessageReceiver.m
    ${SYPHON_SRC_DIR}/SyphonMessageSender.m
    ${SYPHON_SRC_DIR}/SyphonMessaging.m
    ${SYPHON_SRC_DIR}/SyphonPrivate.m
    ${SYPHON_SRC_DIR}/SyphonServerBase.m
    ${SYPHON_SRC_DIR}/SyphonServerConnectionManager.m
    ${SYPHON_SRC_DIR}/SyphonServerDirectory.m
    ${SYPHON_SRC_DIR}/SyphonDispatch.c
)

# Its public headers name each other as <Syphon/...>, the way a framework is
# included; a directory of that name stands in for one, here and installed.
file(GLOB SYPHON_HEADERS "${SYPHON_SRC_DIR}/*.h")
file(COPY ${SYPHON_HEADERS} DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/include/Syphon")
target_include_directories(syphon PRIVATE
    ${SYPHON_SRC_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}/include
)

# Objective-C with ARC and the prefix header, as the framework's own project
# builds it.
target_compile_options(syphon PRIVATE
    $<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc>
    "SHELL:-include ${SYPHON_SRC_DIR}/Syphon_Prefix.pch"
    # Third-party code: its warnings are not ours to fix.
    -w
)
target_link_libraries(syphon PRIVATE
    "-framework Foundation"
    "-framework Cocoa"
    "-framework IOSurface"
    "-framework CoreVideo"
)

include(GNUInstallDirs)
install(TARGETS syphon
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${SYPHON_HEADERS} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/Syphon)
