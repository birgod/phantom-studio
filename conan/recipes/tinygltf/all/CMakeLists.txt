cmake_minimum_required(VERSION 3.15)
project(tinygltf C)

# tinygltf v3 is one C source, its header and the JSON parser the source
# includes. TINYGLTF_SRC_DIR is the unpacked source; this file sits above it.
# No filesystem or image decoding: the caller reads files and decodes images.
add_library(tinygltf STATIC ${TINYGLTF_SRC_DIR}/tiny_gltf_v3.c)
set_target_properties(tinygltf PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    PUBLIC_HEADER ${TINYGLTF_SRC_DIR}/tiny_gltf_v3.h)

include(GNUInstallDirs)
install(TARGETS tinygltf
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
