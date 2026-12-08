if(PH_USE_CONAN)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        ph_conan_install(
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
        )
    else()
        ph_conan_install()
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
# Global: the plugins that read XML themselves (URDF, MJCF) link this one. A
# find_package of their own would read the generated config at the top of the
# build tree, which every plugin's conan install rewrites -- by the time they
# look, it may describe another version, or one with nothing to link.
find_package(pugixml REQUIRED CONFIG GLOBAL)
find_package(freetype REQUIRED CONFIG)
# Linux uses the system's fontconfig: Qt loads it into the same process, and it
# reads the system's fonts.conf and cache, which a copy of another version
# misreads. Through pkg-config: find_package would also take a Conan-generated
# FindFontconfig.cmake left in the build folder.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PH_FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
    add_library(Fontconfig::Fontconfig ALIAS PkgConfig::PH_FONTCONFIG)
else()
    find_package(Fontconfig REQUIRED CONFIG)
endif()
find_package(spdlog REQUIRED CONFIG)
find_package(MbedTLS REQUIRED CONFIG)
find_package(httplib REQUIRED CONFIG)
find_package(miniaudio REQUIRED CONFIG)
find_package(ufbx REQUIRED CONFIG)
find_package(libtess2 REQUIRED CONFIG)
find_package(meshoptimizer REQUIRED CONFIG)
find_package(mcap REQUIRED CONFIG)
find_package(zstd REQUIRED CONFIG)
find_package(lz4 REQUIRED CONFIG)
find_package(highway REQUIRED CONFIG)

# Shader compiler selection. Shaders are authored in HLSL (the SDL GPU canonical
# form). Windows (DXIL) and Linux (SPIR-V) only need the standalone `dxc` CLI, so
# prefer a system dxc to avoid building DXC from source. macOS (MSL) additionally
# needs SPIRV-Cross with SDL GPU's Metal binding remap, which only SDL_shadercross
# provides, so Apple always falls back to the vendored shadercross.
if(NOT APPLE)
    find_program(PH_DXC_EXECUTABLE NAMES dxc)
endif()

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

    if(NOT TARGET shadercross)
        message(FATAL_ERROR "No shader compiler: install `dxc` (PATH) or initialize 3rdparty/SDL_shadercross with submodules.")
    endif()

    message(STATUS "Shader compiler: shadercross (3rdparty/SDL_shadercross)")
endif()

# Sources compiled more than once, each time with different defines. One source
# per material family beats one file per variant: the lighting loop and the
# surface inputs are written once, and a new variant is a line here rather than
# another copy that drifts.
ph_compile_shaders(PhEngineShaders
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/shader
    OUTPUT_DIR ${PH_SHADER_DIR}
    VARIANTS
        "surface.vert|surface.vert.hlsl|"
        "surface_instanced.vert|surface.vert.hlsl|PH_INSTANCED"
        "surface_pbr.frag|surface.frag.hlsl|PH_SURFACE_PBR"
        "surface_lit.frag|surface.frag.hlsl|PH_SURFACE_LIT"
        "surface_unlit.frag|surface.frag.hlsl|PH_SURFACE_UNLIT"
        "projector_depth.vert|projector_depth.vert.hlsl|"
        "projector_depth.frag|projector_depth.frag.hlsl|"
        "projector_depth_cutout.vert|projector_depth.vert.hlsl|PH_CUTOUT"
        "projector_depth_cutout.frag|projector_depth.frag.hlsl|PH_CUTOUT"
        "sprite.frag|sprite.frag.hlsl|"
        "sprite_grade.frag|sprite.frag.hlsl|PH_SPRITE_GRADE"
        "sprite_grade_lut.frag|sprite.frag.hlsl|PH_SPRITE_GRADE PH_SPRITE_LUT"
        "tonemap.frag|tonemap.frag.hlsl|"
        "tonemap_edl.frag|tonemap.frag.hlsl|PH_TONEMAP_EDL"
        "ycocg_resolve.frag|ycocg_resolve.frag.hlsl|"
        "ycocg_resolve_alpha.frag|ycocg_resolve.frag.hlsl|PH_YCOCG_ALPHA"
)

# Collect all source files recursively
file(GLOB_RECURSE ENGINE_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE ENGINE_HEADERS
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp
)

# The SIMD kernels (src/simd/) give the same bytes on every instruction set,
# and as their plain loops do: a compiler must not fuse a multiply and an add,
# which it may otherwise (GCC's default for C++, wherever the set has FMA --
# AVX2, and every arm64 build). Without the precompiled header, whose flags
# would then differ.
file(GLOB PH_SIMD_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/simd/*.cpp)
set_source_files_properties(${PH_SIMD_SOURCES} PROPERTIES
    SKIP_PRECOMPILE_HEADERS ON
    COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")

# Group files for IDE
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ENGINE_SOURCES} ${ENGINE_HEADERS})

# Create single DLL
add_library(PhEngine SHARED ${ENGINE_SOURCES} ${ENGINE_HEADERS})
add_dependencies(PhEngine PhEngineShaders)
if(MSVC)
    target_compile_options(PhEngine
        PRIVATE /FS
        PUBLIC /utf-8
    )
endif()

# DLL export/import definitions
target_compile_definitions(PhEngine
    PRIVATE
        PH_ENGINE_BUILD_DLL      # Building the DLL
    INTERFACE
        PH_ENGINE_USE_DLL        # Using the DLL
)

# Build stamp, read back through PhVersion.
#
# A generated header, not compile definitions. A definition belongs to the
# whole target, and every object depends on the target's flags, so a new commit
# (or a version bump) rebuilt all of PhEngine to restamp the one file that
# reads it. file(GENERATE) rewrites only when the content differs, and
# CMAKE_INCLUDE_CURRENT_DIR already has this target's binary dir on the
# include path.
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PhBuildStamp.hpp"
    CONTENT "#define PH_APP_NAME \"Phantom Studio\"
#define PH_GIT_COMMIT \"${PH_GIT_COMMIT}\"
#define PH_APP_COPYRIGHT \"${PH_APP_COPYRIGHT}\"
"
)
# The version on its own, on the public include path: every plugin stamps the
# engine it was built against into its ABI descriptor (PhPluginAbi.hpp). Apart
# from the build stamp because that one changes with every commit, and this
# only with a version bump.
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/PhAppVersion.hpp"
    CONTENT "#pragma once
#define PH_APP_VERSION \"${PROJECT_VERSION}\"
"
)

# The static libraries linked in here export nothing: the engine's API is its
# own code. ELF symbol lookup is global, so an exported copy would win for every
# library loaded afterwards -- a plugin's own yaml-cpp or mbedtls, the zstd
# GStreamer loads -- and two versions over one allocation crash. Anything that
# must be one instance across modules is the engine's API or a shared library:
# a test that calls SDL on the engine's windows talks to another SDL. A Windows
# DLL exports only what it marks; macOS (-load_hidden) is not done yet.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhEngine PRIVATE "LINKER:--exclude-libs,ALL")
endif()

# One include root: a header is reached by its path from src/
# (#include "scene/3d/PhNode3d.hpp"), so a line that crosses a layer says so,
# and adding a folder changes no compiler flags -- with every folder on the
# path, a new one rebuilt everything that links the engine.
target_include_directories(PhEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:include>
)

# libjpeg-turbo target name depends on whether it was built as shared or static
if(TARGET libjpeg-turbo::jpeg)
    set(JPEG_TARGET libjpeg-turbo::jpeg)
else()
    set(JPEG_TARGET libjpeg-turbo::jpeg-static)
endif()

# Link external dependencies
target_link_libraries(PhEngine
    PUBLIC
        Eigen3::Eigen
    PRIVATE
        # What writes the log is PhLog's business: PhLog.hpp formats with
        # std::format and hands sinks its own Record.
        spdlog::spdlog
        # The document formats are PhArchive's to speak: no engine header
        # names one of these, so nothing outside the engine reaches them. A
        # plugin that needs a format's own API (URDF's XML) links it itself.
        nlohmann_json::nlohmann_json
        tomlplusplus::tomlplusplus
        yaml-cpp::yaml-cpp
        pugixml::pugixml
        SDL3::SDL3
        libyuv::libyuv
        ${JPEG_TARGET}
        PNG::PNG
        tinygltf::tinygltf
        ufbx::ufbx
        libtess2::libtess2
        meshoptimizer::meshoptimizer
        mcap::mcap
        zstd::libzstd_static
        LZ4::lz4_static
        highway::hwy
        Freetype::Freetype
        Fontconfig::Fontconfig
        avbridge
        httplib::httplib
        miniaudio::miniaudio
        MbedTLS::mbedtls
        MbedTLS::mbedx509
        MbedTLS::tfpsacrypto
        $<$<PLATFORM_ID:Windows>:ws2_32>
        $<$<PLATFORM_ID:Windows>:dxgi>
)

# The display link a display's refresh is taken from (PhDisplayClock) is
# AppKit's, which is spoken in Objective-C: that one file is compiled as
# Objective-C++, the rest stays C++.
if(APPLE)
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/src/output/PhDisplayClock.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    # PhCharset: macOS's iconv is a library of its own (glibc's is in libc).
    target_link_libraries(PhEngine PRIVATE
        "-framework AppKit"
        "-framework QuartzCore"
        iconv
    )
endif()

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
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
    )
    # Functions and variables stay inside the library unless marked PH_API.
    # Types are another matter: a type is not something a library can keep to
    # itself. The editor, a plugin and a test all name the engine's vectors,
    # enums and structs in code of their own, and hand them over in a
    # PhVariant -- and what the engine does with one starts from its typeid.
    #
    # Apple's C++ library takes a hidden type to live in one binary, and tells
    # two such apart by address rather than by name. So hidden along with
    # everything else, the engine's PhVector3f and the editor's were two
    # types: the registry knew nothing of the one that came from outside, and
    # a property holding one could be neither read nor set. libstdc++ and
    # MSVC compare names, which is why only macOS has to be told: types are
    # visible, as on Windows they always are.
    if(APPLE)
        target_compile_options(PhEngine PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-fvisibility-ms-compat>)
    else()
        set_target_properties(PhEngine PROPERTIES CXX_VISIBILITY_PRESET hidden)
    endif()
endif()

# Output directories
set_target_properties(PhEngine PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The engine and the shaders it loads from exe://shader. The shaders are named
# one by one rather than taken as a directory: bin/shader keeps whatever an
# earlier build compiled, and only this build's set should ship.
ph_install_target(PhEngine)
get_target_property(SHADER_BINARIES PhEngineShaders PH_SHADER_BINARIES)
install(FILES ${SHADER_BINARIES}
    DESTINATION "${PH_INSTALL_DIR}/shader"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

# Export compile commands for IDE support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PH_ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
