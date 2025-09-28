if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    conan_install(
        ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
        SETTINGS
            compiler.cppstd=20
            qt/*:compiler.cppstd=gnu20
        CONFIGS
            tools.system.package_manager:mode=install
            tools.system.package_manager:sudo=True
        OPTIONS
            use_system_qt=False
    )
else()
    conan_install(
        ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
        SETTINGS
            compiler.cppstd=20
    )
endif()

# Find required packages
find_package(Eigen3 REQUIRED CONFIG)
find_package(stb REQUIRED CONFIG)
find_package(SDL3 REQUIRED CONFIG)

# Collect all source files recursively
file(GLOB CONAN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py)

file(GLOB_RECURSE ENGINE_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE ENGINE_HEADERS
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp
)

# Group files for IDE
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${CONAN_FILE} ${ENGINE_SOURCES} ${ENGINE_HEADERS})

# Create single DLL
add_library(PhEngine SHARED ${CONAN_FILE} ${ENGINE_SOURCES} ${ENGINE_HEADERS})

# DLL export/import definitions
target_compile_definitions(PhEngine
    PRIVATE
        PH_ENGINE_BUILD_DLL      # Building the DLL
    INTERFACE
        PH_ENGINE_USE_DLL        # Using the DLL
)

# Include directories - all subdirectories
target_include_directories(PhEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/core>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/math>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/graphics>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scripting>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/plugin>
        $<INSTALL_INTERFACE:include>
)

# C++20 requirement
target_compile_features(PhEngine PUBLIC cxx_std_20)

# Link external dependencies
target_link_libraries(PhEngine
    PUBLIC
        Eigen3::Eigen
    PRIVATE
        SDL3::SDL3
        stb::stb
        bgfx
)

# Platform-specific DLL settings
if(WIN32)
    set_target_properties(PhEngine PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS OFF   # Use explicit PH_API only
        PREFIX ""                         # PhEngine.dll not libPhEngine.dll
    )

    # Windows specific compile options
    target_compile_definitions(PhEngine PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
elseif(UNIX)
    set_target_properties(PhEngine PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
    )
endif()

# Output directories
set_target_properties(PhEngine PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# Export compile commands for IDE support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
