# Vendored sources the engine and the editor build against. A dependency only
# one plugin needs lives with that plugin (plugins/Phantom<Id>/3rdparty), so
# turning the plugin off takes its submodule out of the tree with it.

set(QT_VERSION_MAJOR 6)
set(QT_NO_PRIVATE_MODULE_WARNING ON CACHE BOOL "Disable Qt private module warning" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Disable QtADS option" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/Qt-Advanced-Docking-System)
set_target_properties(qtadvanceddocking-qt6 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
# Just the library, beside the editor that loads it. The project's own install
# rules lay out an SDK (headers, import library, CMake package) for someone
# building against it, which is not what a package of the application wants.
install(TARGETS qtadvanceddocking-qt6
    RUNTIME DESTINATION . COMPONENT ${PH_INSTALL_COMPONENT}
    LIBRARY DESTINATION . COMPONENT ${PH_INSTALL_COMPONENT}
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

# Add libavbridge (media decode/encode through platform/runtime backends).
# Keep libavbridge inside PhEngine. Media codec plugins register through the
# engine API so they all reach this one static instance and its codec registry.
set(AVB_BUILD_SHARED OFF CACHE BOOL "Build libavbridge static" FORCE)
# Media Foundation does not expose unknown QuickTime sample entries (HAP), so
# keep the runtime-loaded FFmpeg demuxer available as the AUTO fallback.
if(WIN32 AND PH_ENABLE_HAP)
    set(AVB_ENABLE_FFMPEG ON CACHE BOOL "Enable FFmpeg runtime backend" FORCE)
endif()
set(AVB_BUILD_EXAMPLES OFF CACHE BOOL "Disable libavbridge examples" FORCE)
set(AVB_BUILD_TESTS OFF CACHE BOOL "Disable libavbridge tests" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/libavbridge)
set_target_properties(avbridge PROPERTIES POSITION_INDEPENDENT_CODE ON)
