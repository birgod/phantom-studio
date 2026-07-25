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
find_package(MbedTLS REQUIRED CONFIG)
find_package(httplib REQUIRED CONFIG)

# Shader compiler selection. Shaders are authored in HLSL (the SDL GPU canonical
# form). Windows (DXIL) and Linux (SPIR-V) only need the standalone `dxc` CLI, so
# prefer a system dxc to avoid building DXC from source. macOS (MSL) additionally
# needs SPIRV-Cross with SDL GPU's Metal binding remap, which only SDL_shadercross
# provides, so Apple always falls back to the vendored shadercross.
if(NOT APPLE)
    find_program(PH_DXC_EXECUTABLE NAMES dxc)
endif()

set(PH_SHADERCROSS_COMMAND)
set(PH_SHADERCROSS_DEPENDS)
if(PH_DXC_EXECUTABLE)
    message(STATUS "Shader compiler: dxc (${PH_DXC_EXECUTABLE})")
else()
    # Fall back to building the vendored SDL_shadercross (bundles DXC).
    if(EXISTS "${PROJECT_SOURCE_DIR}/3rdparty/SDL_shadercross/CMakeLists.txt" AND NOT TARGET shadercross)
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
        # SPIRV-Tools enables -Werror; newer GCC's spurious -Warray-bounds in
        # timer.h then breaks the build. Disable -Werror for the vendored copy.
        set(SPIRV_WERROR OFF CACHE BOOL "Disable -Werror in vendored SPIRV-Tools" FORCE)
        add_subdirectory(
            "${PROJECT_SOURCE_DIR}/3rdparty/SDL_shadercross"
            "${CMAKE_BINARY_DIR}/3rdparty/SDL_shadercross"
            EXCLUDE_FROM_ALL
        )
    endif()

    if(TARGET shadercross)
        set(PH_SHADERCROSS_COMMAND "$<TARGET_FILE:shadercross>")
        set(PH_SHADERCROSS_DEPENDS shadercross)
        # The CLI links the static SDL3; on Linux/Wayland that also needs libdecor
        # (same as PhEngine below), otherwise the link fails on libdecor_* symbols.
        if(UNIX AND NOT APPLE)
            find_library(LIBDECOR_LIBRARY NAMES decor-0)
            if(LIBDECOR_LIBRARY)
                target_link_libraries(shadercross PRIVATE ${LIBDECOR_LIBRARY})
            endif()
        endif()
    endif()

    if(NOT PH_SHADERCROSS_COMMAND)
        message(FATAL_ERROR "No shader compiler: install `dxc` (PATH) or initialize 3rdparty/SDL_shadercross with submodules.")
    endif()

    message(STATUS "Shader compiler: shadercross (3rdparty/SDL_shadercross)")
endif()

set(SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/shader)
set(SHADER_BINARY_DIR ${PH_SHADER_DIR})

file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS ${SHADER_SOURCE_DIR}/*.hlsl)

set(SHADER_BINARIES)
foreach(SHADER_SOURCE ${SHADER_SOURCES})
    get_filename_component(SHADER_FILE ${SHADER_SOURCE} NAME)
    # gizmo.vert.hlsl -> gizmo.vert -> gizmo.vert.spv
    string(REGEX REPLACE "\\.hlsl$" "" SHADER_NAME ${SHADER_FILE})

    if(SHADER_NAME MATCHES "\\.vert$")
        set(SHADER_STAGE vertex)
        set(SHADER_PROFILE vs_6_0)
    elseif(SHADER_NAME MATCHES "\\.frag$")
        set(SHADER_STAGE fragment)
        set(SHADER_PROFILE ps_6_0)
    else()
        message(FATAL_ERROR "Unsupported shader name for ${SHADER_FILE}")
    endif()

    if(WIN32)
        set(SHADER_DEST DXIL)
        set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.dxil)
        set(SHADER_COMMENT_BACKEND "Direct3D 12")
    elseif(APPLE)
        set(SHADER_DEST MSL)
        set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.msl)
        set(SHADER_COMMENT_BACKEND "Metal")
    else()
        set(SHADER_DEST SPIRV)
        set(SHADER_BINARY ${SHADER_BINARY_DIR}/${SHADER_NAME}.spv)
        set(SHADER_COMMENT_BACKEND "SPIR-V")
    endif()

    if(PH_DXC_EXECUTABLE)
        # Direct dxc invocation, mirroring shadercross's own DXC arguments.
        set(SHADER_COMPILE_COMMAND ${PH_DXC_EXECUTABLE} -E main -T ${SHADER_PROFILE})
        if(NOT WIN32)
            # SPIR-V (Vulkan): HLSL register spaces map straight to descriptor sets,
            # matching SDL GPU's expected layout (no binding shift).
            list(APPEND SHADER_COMPILE_COMMAND
                -spirv
                -fspv-flatten-resource-arrays
                -fspv-preserve-bindings
                -fspv-preserve-interface
            )
        endif()
        list(APPEND SHADER_COMPILE_COMMAND -Fo ${SHADER_BINARY} ${SHADER_SOURCE})
    else()
        set(SHADER_COMPILE_COMMAND ${PH_SHADERCROSS_COMMAND}
            ${SHADER_SOURCE}
            --source HLSL
            --dest ${SHADER_DEST}
            --stage ${SHADER_STAGE}
            --entrypoint main
            --output ${SHADER_BINARY}
        )
    endif()

    add_custom_command(
        OUTPUT ${SHADER_BINARY}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
        COMMAND ${SHADER_COMPILE_COMMAND}
        DEPENDS ${SHADER_SOURCE} ${PH_SHADERCROSS_DEPENDS}
        COMMENT "Compiling ${SHADER_COMMENT_BACKEND} shader: ${SHADER_NAME}"
    )

    list(APPEND SHADER_BINARIES ${SHADER_BINARY})
endforeach()

add_custom_target(PhEngineShaders ALL DEPENDS ${SHADER_BINARIES})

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
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/image>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/codec/pointcloud>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gpu>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/texture>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/font>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/audio>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/media>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/script>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/text>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/animation>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/ml>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/resource/ai>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/media>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/sound>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/physics>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/3d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/3d/components>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/2d>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/2d/components>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/graph>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scene/graph/nodes>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/animation>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/scripting>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/ai>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/ml>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/plugin>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/serialization>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/config>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/asset>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/asset/preview>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/os>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/serial>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/peripheral>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/network>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/output>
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
        avbridge
        httplib::httplib
        MbedTLS::mbedtls
        MbedTLS::mbedx509
        MbedTLS::mbedcrypto
        $<$<BOOL:${LIBDECOR_LIBRARY}>:${LIBDECOR_LIBRARY}>
        $<$<PLATFORM_ID:Windows>:ws2_32>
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
