if(USE_CONAN)
    conan_bool(CONAN_USE_SYSTEM_SDL ${USE_SYSTEM_SDL})
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        conan_install(
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
            OPTIONS
                use_system_sdl=${CONAN_USE_SYSTEM_SDL}
        )
    else()
        conan_install(
            OPTIONS
                use_system_sdl=${CONAN_USE_SYSTEM_SDL}
        )
    endif()
endif()

# Find required packages
find_package(Eigen3 REQUIRED CONFIG)
find_package(libjpeg-turbo REQUIRED CONFIG)
find_package(PNG REQUIRED CONFIG)
find_package(libyuv REQUIRED CONFIG)
find_package(SDL3 REQUIRED CONFIG)
find_package(TinyGLTF REQUIRED CONFIG)
find_package(tomlplusplus REQUIRED CONFIG)
find_package(nlohmann_json REQUIRED CONFIG)
find_package(yaml-cpp REQUIRED CONFIG)
find_package(pugixml REQUIRED CONFIG)
find_package(freetype REQUIRED CONFIG)
find_package(msdfgen REQUIRED CONFIG)
find_package(earcut_hpp REQUIRED CONFIG)
find_package(spdlog REQUIRED CONFIG)

# Find glslc for shader compilation
# SPIR-V shaders work on all SDL GPU backends (Vulkan, D3D12, Metal)
find_package(Vulkan COMPONENTS glslc)
if(Vulkan_glslc_FOUND)
    set(GLSLC_EXECUTABLE ${Vulkan_GLSLC_EXECUTABLE})
else()
    find_program(GLSLC_EXECUTABLE glslc)
endif()

if(GLSLC_EXECUTABLE)
    message(STATUS "glslc found: ${GLSLC_EXECUTABLE}")

    # Shader source directory
    set(SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shader)
    set(SHADER_BINARY_DIR ${CMAKE_BINARY_DIR}/bin/shader)

    # Create shader binary directory
    file(MAKE_DIRECTORY ${SHADER_BINARY_DIR})

    # Compile shaders
    file(GLOB SHADER_SOURCES
        ${SHADER_SOURCE_DIR}/*.vert
        ${SHADER_SOURCE_DIR}/*.frag
    )

    set(SHADER_BINARIES)
    foreach(SHADER_SOURCE ${SHADER_SOURCES})
        get_filename_component(SHADER_NAME ${SHADER_SOURCE} NAME)
        set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.spv)

        add_custom_command(
            OUTPUT ${SHADER_BINARY}
            COMMAND ${GLSLC_EXECUTABLE} ${SHADER_SOURCE} -o ${SHADER_BINARY}
            DEPENDS ${SHADER_SOURCE}
            COMMENT "Compiling shader: ${SHADER_NAME}"
        )

        list(APPEND SHADER_BINARIES ${SHADER_BINARY})
    endforeach()

    # Add custom target for shaders
    add_custom_target(PhEngineShaders ALL DEPENDS ${SHADER_BINARIES})
else()
    message(WARNING "glslc not found - shaders will not be compiled.")
    message(WARNING "  Windows: scoop install vulkan")
    message(WARNING "  Ubuntu:  sudo apt install vulkan-tools")
    message(WARNING "  Arch:    sudo pacman -S vulkan-tools")
endif()

# Collect all source files recursively
file(GLOB_RECURSE ENGINE_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE ENGINE_HEADERS
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp
)

# Group files for IDE
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ENGINE_SOURCES} ${ENGINE_HEADERS})

# Create single DLL
add_library(PhEngine SHARED ${ENGINE_SOURCES} ${ENGINE_HEADERS})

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
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/reflection>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/math>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/image>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/graphics>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/texture>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/font>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/3d/components>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/2d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/2d/components>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/graph>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/graph/nodes>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scripting>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/plugin>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/serialization>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/config>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/asset>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/os>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/command>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/operation>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/event>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/image/impl>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/3d/impl>
)

# libjpeg-turbo target name depends on whether it was built as shared or static
if(TARGET libjpeg-turbo::jpeg)
    set(JPEG_TARGET libjpeg-turbo::jpeg)
else()
    set(JPEG_TARGET libjpeg-turbo::jpeg-static)
endif()

# On Linux/Wayland, SDL3 requires libdecor for window decorations
if(UNIX AND NOT APPLE)
    find_library(LIBDECOR_LIBRARY NAMES decor-0)
endif()

# Link external dependencies
target_link_libraries(PhEngine
    PUBLIC
        Eigen3::Eigen
        tomlplusplus::tomlplusplus
        nlohmann_json::nlohmann_json
        yaml-cpp::yaml-cpp
        pugixml::pugixml
        spdlog::spdlog
    PRIVATE
        SDL3::SDL3
        libyuv::libyuv
        ${JPEG_TARGET}
        PNG::PNG
        TinyGLTF::TinyGLTF
        ufbx
        Freetype::Freetype
        msdfgen::msdgen-all-unofficial
        earcut_hpp::earcut_hpp
        $<$<BOOL:${LIBDECOR_LIBRARY}>:${LIBDECOR_LIBRARY}>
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

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
