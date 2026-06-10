if(USE_CONAN)
    conan_bool(CONAN_USE_SYSTEM_SDL ${USE_SYSTEM_SDL})
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        conan_install(
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
            OPTIONS
                &:use_system_sdl=${CONAN_USE_SYSTEM_SDL}
        )
    else()
        conan_install(
            OPTIONS
                &:use_system_sdl=${CONAN_USE_SYSTEM_SDL}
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
find_package(Fontconfig REQUIRED CONFIG)
find_package(spdlog REQUIRED CONFIG)

if((WIN32 OR APPLE) AND EXISTS "${PROJECT_SOURCE_DIR}/3rdparty/SDL_shadercross/CMakeLists.txt" AND NOT TARGET shadercross)
    if(WIN32 AND NOT D3D12_INCLUDE_DIR)
        file(GLOB PH_WINDOWS_KIT_INCLUDE_DIRS
            LIST_DIRECTORIES true
            "C:/Program Files (x86)/Windows Kits/10/Include/10.*"
        )
        if(PH_WINDOWS_KIT_INCLUDE_DIRS)
            list(SORT PH_WINDOWS_KIT_INCLUDE_DIRS)
            list(POP_BACK PH_WINDOWS_KIT_INCLUDE_DIRS PH_WINDOWS_KIT_INCLUDE_DIR)
            set(D3D12_INCLUDE_DIR "${PH_WINDOWS_KIT_INCLUDE_DIR}/um" CACHE PATH "path to WIN10 SDK d3d12 headers" FORCE)
            set(DXGI_INCLUDE_DIR "${PH_WINDOWS_KIT_INCLUDE_DIR}/shared" CACHE PATH "path to WIN10 SDK dxgi headers" FORCE)
        endif()
    endif()

    set(SDLSHADERCROSS_DXC ON CACHE BOOL "Enable HLSL compilation via DXC" FORCE)
    set(SDLSHADERCROSS_SHARED OFF CACHE BOOL "Build shared SDL_shadercross library" FORCE)
    set(SDLSHADERCROSS_STATIC ON CACHE BOOL "Build static SDL_shadercross library" FORCE)
    set(SDLSHADERCROSS_SPIRVCROSS_SHARED OFF CACHE BOOL "Link to shared library variants of dependencies" FORCE)
    set(SDLSHADERCROSS_VENDORED ON CACHE BOOL "Use vendored SDL_shadercross dependencies" FORCE)
    set(SDLSHADERCROSS_CLI ON CACHE BOOL "Build shadercross command line executable" FORCE)
    set(SDLSHADERCROSS_CLI_STATIC OFF CACHE BOOL "Link shadercross CLI with static SDL3" FORCE)
    set(SDLSHADERCROSS_INSTALL OFF CACHE BOOL "Install SDL_shadercross" FORCE)
    set(SDLSHADERCROSS_TESTS OFF CACHE BOOL "Build SDL_shadercross tests" FORCE)
    set(SPIRV_SKIP_TESTS ON CACHE BOOL "Skip vendored SPIRV-Tools tests" FORCE)
    add_subdirectory(
        "${PROJECT_SOURCE_DIR}/3rdparty/SDL_shadercross"
        "${CMAKE_BINARY_DIR}/3rdparty/SDL_shadercross"
        EXCLUDE_FROM_ALL
    )
endif()

# Find glslc for shader compilation.
find_package(Vulkan COMPONENTS glslc)
if(Vulkan_glslc_FOUND)
    set(GLSLC_EXECUTABLE ${Vulkan_GLSLC_EXECUTABLE})
else()
    find_program(GLSLC_EXECUTABLE glslc)
endif()

set(PH_SHADERCROSS_COMMAND)
set(PH_SHADERCROSS_DEPENDS)
if(TARGET shadercross)
    set(PH_SHADERCROSS_COMMAND "$<TARGET_FILE:shadercross>")
    set(PH_SHADERCROSS_DEPENDS shadercross)
elseif(WIN32 OR APPLE)
    find_program(SHADERCROSS_EXECUTABLE
        NAMES shadercross SDL_shadercross sdl-shadercross
    )
    if(SHADERCROSS_EXECUTABLE)
        set(PH_SHADERCROSS_COMMAND "${SHADERCROSS_EXECUTABLE}")
    endif()
endif()

if(APPLE)
    if(NOT PH_SHADERCROSS_COMMAND)
        find_program(SPIRV_CROSS_EXECUTABLE spirv-cross)
    endif()
endif()

if((WIN32 OR APPLE) AND NOT GLSLC_EXECUTABLE)
    message(FATAL_ERROR "glslc is required to compile Phantom shaders for the platform graphics backend. Install the Vulkan SDK or a package that provides glslc.")
endif()

if(APPLE AND NOT PH_SHADERCROSS_COMMAND AND NOT SPIRV_CROSS_EXECUTABLE)
    message(FATAL_ERROR "shadercross or spirv-cross is required to convert Phantom shaders to MSL for the Metal backend on macOS.")
endif()

if(WIN32 AND NOT PH_SHADERCROSS_COMMAND)
    message(FATAL_ERROR "shadercross is required to convert Phantom shaders to DXIL for the Direct3D 12 backend on Windows. Initialize 3rdparty/SDL_shadercross or make shadercross.exe available on PATH.")
endif()

if(GLSLC_EXECUTABLE)
    message(STATUS "glslc found: ${GLSLC_EXECUTABLE}")
    if(TARGET shadercross)
        message(STATUS "shadercross target found: 3rdparty/SDL_shadercross")
    elseif(PH_SHADERCROSS_COMMAND)
        message(STATUS "shadercross found: ${SHADERCROSS_EXECUTABLE}")
    elseif(APPLE)
        message(STATUS "spirv-cross found: ${SPIRV_CROSS_EXECUTABLE}")
    endif()

    # Shader source directory
    set(SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shader)
    set(SHADER_BINARY_DIR ${PH_SHADER_DIR})

    # Create shader binary directory
    # Compile shaders
    file(GLOB SHADER_SOURCES
        ${SHADER_SOURCE_DIR}/*.vert
        ${SHADER_SOURCE_DIR}/*.frag
    )

    set(SHADER_BINARIES)
    foreach(SHADER_SOURCE ${SHADER_SOURCES})
        get_filename_component(SHADER_NAME ${SHADER_SOURCE} NAME)
        if(WIN32 OR APPLE)
            if(SHADER_NAME MATCHES "\\.vert$")
                set(SHADER_STAGE vertex)
                set(SPIRV_CROSS_STAGE vert)
            elseif(SHADER_NAME MATCHES "\\.frag$")
                set(SHADER_STAGE fragment)
                set(SPIRV_CROSS_STAGE frag)
            else()
                message(FATAL_ERROR "Unsupported shader extension for ${SHADER_NAME}")
            endif()

            set(SHADER_SPIRV ${SHADER_BINARY_DIR}/${SHADER_NAME}.spv)

            if(WIN32)
                set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.dxil)
                add_custom_command(
                    OUTPUT ${SHADER_BINARY}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
                    COMMAND ${GLSLC_EXECUTABLE} ${SHADER_SOURCE} -o ${SHADER_SPIRV}
                    COMMAND ${PH_SHADERCROSS_COMMAND}
                        ${SHADER_SPIRV}
                        --source SPIRV
                        --dest DXIL
                        --stage ${SHADER_STAGE}
                        --entrypoint main
                        --output ${SHADER_BINARY}
                    DEPENDS ${SHADER_SOURCE} ${PH_SHADERCROSS_DEPENDS}
                    COMMENT "Compiling Direct3D 12 shader: ${SHADER_NAME}"
                )
            elseif(PH_SHADERCROSS_COMMAND)
                set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.msl)
                add_custom_command(
                    OUTPUT ${SHADER_BINARY}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
                    COMMAND ${GLSLC_EXECUTABLE} ${SHADER_SOURCE} -o ${SHADER_SPIRV}
                    COMMAND ${PH_SHADERCROSS_COMMAND}
                        ${SHADER_SPIRV}
                        --source SPIRV
                        --dest MSL
                        --stage ${SHADER_STAGE}
                        --entrypoint main
                        --output ${SHADER_BINARY}
                    DEPENDS ${SHADER_SOURCE} ${PH_SHADERCROSS_DEPENDS}
                    COMMENT "Compiling Metal shader: ${SHADER_NAME}"
                )
            else()
                set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.msl)
                add_custom_command(
                    OUTPUT ${SHADER_BINARY}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
                    COMMAND ${GLSLC_EXECUTABLE} ${SHADER_SOURCE} -o ${SHADER_SPIRV}
                    COMMAND ${SPIRV_CROSS_EXECUTABLE}
                        ${SHADER_SPIRV}
                        --msl
                        --stage ${SPIRV_CROSS_STAGE}
                        --entry main
                        --output ${SHADER_BINARY}
                    DEPENDS ${SHADER_SOURCE}
                    COMMENT "Compiling Metal shader: ${SHADER_NAME}"
                )
            endif()
        else()
            set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.spv)

            add_custom_command(
                OUTPUT ${SHADER_BINARY}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
                COMMAND ${GLSLC_EXECUTABLE} ${SHADER_SOURCE} -o ${SHADER_BINARY}
                DEPENDS ${SHADER_SOURCE}
                COMMENT "Compiling shader: ${SHADER_NAME}"
            )
        endif()

        list(APPEND SHADER_BINARIES ${SHADER_BINARY})
    endforeach()

    # Add custom target for shaders
    add_custom_target(PhEngineShaders ALL DEPENDS ${SHADER_BINARIES})
else()
    message(WARNING "glslc not found - shaders will not be compiled.")
    message(WARNING "  macOS:   install Vulkan SDK or a package that provides glslc")
    message(WARNING "  Windows: install Vulkan SDK or a package that provides glslc")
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
        libtess2
        Freetype::Freetype
        Fontconfig::Fontconfig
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
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Export compile commands for IDE support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
