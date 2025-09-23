find_package(Eigen3 REQUIRED CONFIG)
find_package(stb REQUIRED CONFIG)
find_package(SDL3 REQUIRED CONFIG)

# Subdirectories
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/core)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/math)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/graphics)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/resource)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/scripting)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/plugin)

# Source files
file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

# PhEngine DLL
add_library(PhEngine SHARED ${SOURCES} ${INCLUDES})

# DLL export/import definitions
target_compile_definitions(PhEngine
    PRIVATE
        PH_ENGINE_BUILD_DLL      # Building the DLL
    INTERFACE
        PH_ENGINE_USE_DLL        # Using the DLL
)

# Include directories
target_include_directories(PhEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

# C++20
target_compile_features(PhEngine PUBLIC cxx_std_20)

# Link dependencies
target_link_libraries(PhEngine
    PUBLIC
        PhCore
        PhMath
        PhGraphics
        PhResource
        PhScripting
        PhPlugin
)

# Platform-specific DLL settings
if(WIN32)
    set_target_properties(PhEngine PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS OFF   # Use explicit PH_API only
        PREFIX ""                         # PhEngine.dll not libPhEngine.dll
    )
elseif(UNIX)
    set_target_properties(PhEngine PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
endif()

set_target_properties(PhEngine PROPERTIES
    # For .dll, .so, .dylib on all platforms
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    # For .exe (if any) and dependent DLLs on Windows
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    # For .pdb files on Windows
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
