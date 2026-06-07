set(QT_VERSION_MAJOR 6)
set(QT_NO_PRIVATE_MODULE_WARNING ON CACHE BOOL "Disable Qt private module warning" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Disable QtADS option" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/Qt-Advanced-Docking-System)
set_target_properties(qtadvanceddocking-qt6 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Add ufbx library
add_library(ufbx STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/ufbx/ufbx.c
)
target_include_directories(ufbx PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/ufbx
)
# Set C99 standard for ufbx and enable PIC
set_target_properties(ufbx PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

# Add libtess2 (non-zero winding polygon tessellation, used for font meshes)
add_library(libtess2 STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/bucketalloc.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/dict.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/geom.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/mesh.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/priorityq.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/sweep.c
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Source/tess.c
)
target_include_directories(libtess2 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libtess2/Include
)
set_target_properties(libtess2 PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)
