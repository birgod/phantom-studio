if(PH_USE_CONAN)
    ph_conan_bool(PH_CONAN_USE_SYSTEM_SDL ${PH_USE_SYSTEM_SDL})
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        ph_conan_install(
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
            OPTIONS
                &:use_system_sdl=${PH_CONAN_USE_SYSTEM_SDL}
        )
    else()
        ph_conan_install(
            OPTIONS
                &:use_system_sdl=${PH_CONAN_USE_SYSTEM_SDL}
        )
    endif()
endif()

# Find required packages
find_package(Eigen3 REQUIRED CONFIG)
find_package(libjpeg-turbo REQUIRED CONFIG)
find_package(PNG REQUIRED CONFIG)
find_package(libyuv REQUIRED CONFIG)
find_package(SDL3 REQUIRED CONFIG)
find_package(tinygltf REQUIRED CONFIG)
find_package(tomlplusplus REQUIRED CONFIG)
find_package(nlohmann_json REQUIRED CONFIG)
find_package(yaml-cpp REQUIRED CONFIG)
find_package(pugixml REQUIRED CONFIG)
find_package(freetype REQUIRED CONFIG)
find_package(Fontconfig REQUIRED CONFIG)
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
            find_library(PH_LIBDECOR_LIBRARY NAMES decor-0)
            if(PH_LIBDECOR_LIBRARY)
                target_link_libraries(shadercross PRIVATE ${PH_LIBDECOR_LIBRARY})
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

# Shared shader headers (lighting, BRDF, ...). Not compiled on their own, but
# every shader is rebuilt when one changes: neither compiler reports what it
# pulled in, so the whole set is the dependency.
file(GLOB SHADER_INCLUDES CONFIGURE_DEPENDS ${SHADER_SOURCE_DIR}/*.hlsli)

# Sources compiled more than once, each time with different defines. One source
# per material family beats one file per variant: the lighting loop and the
# surface inputs are written once, and a new variant is a line here rather than
# another copy that drifts.
#
# Format: "<output name>|<source file>|<space-separated defines>". A source
# listed here is never compiled on its own -- only the variants named below.
set(SHADER_VARIANTS
    "surface.vert|surface.vert.hlsl|"
    "surface_instanced.vert|surface.vert.hlsl|PH_INSTANCED"
    "surface_pbr.frag|surface.frag.hlsl|PH_SURFACE_PBR"
    "surface_lit.frag|surface.frag.hlsl|PH_SURFACE_LIT"
    "surface_unlit.frag|surface.frag.hlsl|PH_SURFACE_UNLIT"
    "sprite.frag|sprite.frag.hlsl|"
    "sprite_grade.frag|sprite.frag.hlsl|PH_SPRITE_GRADE"
    "sprite_grade_lut.frag|sprite.frag.hlsl|PH_SPRITE_GRADE PH_SPRITE_LUT"
    "tonemap.frag|tonemap.frag.hlsl|"
    "tonemap_edl.frag|tonemap.frag.hlsl|PH_TONEMAP_EDL"
    "ycocg_resolve.frag|ycocg_resolve.frag.hlsl|"
    "ycocg_resolve_alpha.frag|ycocg_resolve.frag.hlsl|PH_YCOCG_ALPHA"
)

set(SHADER_JOBS ${SHADER_VARIANTS})
set(SHADER_VARIANT_SOURCES)
foreach(variant IN LISTS SHADER_VARIANTS)
    string(REPLACE "|" ";" variant_parts "${variant}")
    list(GET variant_parts 1 variant_source)
    list(APPEND SHADER_VARIANT_SOURCES ${variant_source})
endforeach()

foreach(SHADER_SOURCE ${SHADER_SOURCES})
    get_filename_component(SHADER_FILE ${SHADER_SOURCE} NAME)
    if(SHADER_FILE IN_LIST SHADER_VARIANT_SOURCES)
        continue()
    endif()
    # gizmo.vert.hlsl -> gizmo.vert -> gizmo.vert.spv
    string(REGEX REPLACE "\\.hlsl$" "" SHADER_NAME ${SHADER_FILE})
    list(APPEND SHADER_JOBS "${SHADER_NAME}|${SHADER_FILE}|")
endforeach()

set(SHADER_BINARIES)
foreach(SHADER_JOB IN LISTS SHADER_JOBS)
    string(REPLACE "|" ";" SHADER_JOB_PARTS "${SHADER_JOB}")
    list(GET SHADER_JOB_PARTS 0 SHADER_NAME)
    list(GET SHADER_JOB_PARTS 1 SHADER_FILE)
    # A trailing empty field is dropped from a CMake list, so a variant with no
    # defines leaves only two parts.
    list(LENGTH SHADER_JOB_PARTS SHADER_JOB_PART_COUNT)
    if(SHADER_JOB_PART_COUNT GREATER 2)
        list(GET SHADER_JOB_PARTS 2 SHADER_DEFINE_NAMES)
        string(REPLACE " " ";" SHADER_DEFINE_NAMES "${SHADER_DEFINE_NAMES}")
    else()
        set(SHADER_DEFINE_NAMES "")
    endif()

    set(SHADER_SOURCE ${SHADER_SOURCE_DIR}/${SHADER_FILE})
    # -D<name> with no space: dxc and shadercross both accept that spelling,
    # and shadercross accepts only that one.
    set(SHADER_DEFINE_FLAGS)
    foreach(define IN LISTS SHADER_DEFINE_NAMES)
        list(APPEND SHADER_DEFINE_FLAGS "-D${define}")
    endforeach()

    if(SHADER_NAME MATCHES "\\.vert$")
        set(SHADER_STAGE vertex)
        set(SHADER_PROFILE vs_6_0)
    elseif(SHADER_NAME MATCHES "\\.frag$")
        set(SHADER_STAGE fragment)
        set(SHADER_PROFILE ps_6_0)
    elseif(SHADER_NAME MATCHES "\\.comp$")
        set(SHADER_STAGE compute)
        set(SHADER_PROFILE cs_6_0)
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
        list(APPEND SHADER_COMPILE_COMMAND
            -I ${SHADER_SOURCE_DIR}
            ${SHADER_DEFINE_FLAGS}
            -Fo ${SHADER_BINARY} ${SHADER_SOURCE})
    else()
        set(SHADER_COMPILE_COMMAND ${PH_SHADERCROSS_COMMAND}
            ${SHADER_SOURCE}
            --source HLSL
            --dest ${SHADER_DEST}
            --stage ${SHADER_STAGE}
            --entrypoint main
            --include ${SHADER_SOURCE_DIR}
            ${SHADER_DEFINE_FLAGS}
            --output ${SHADER_BINARY}
        )
    endif()

    add_custom_command(
        OUTPUT ${SHADER_BINARY}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_BINARY_DIR}
        COMMAND ${SHADER_COMPILE_COMMAND}
        DEPENDS ${SHADER_SOURCE} ${SHADER_INCLUDES} ${PH_SHADERCROSS_DEPENDS}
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

# SDL brings its own xkbcommon, linked in here as a static archive. Its symbols
# must stay internal.
#
# ELF symbol lookup is global: an exported symbol wins for every library loaded
# afterwards, even one carrying its own copy. Qt's XCB platform plugin creates
# an xkb_keymap through the system libxkbcommon and then frees it through
# whichever xkb_keymap_unref won that lookup -- ours. Two implementations over
# one allocation segfaults on the first keyboard event, so an X11 session cannot
# run the editor at all. Hiding these lets each side reach the copy it allocated
# with.
#
# zstd and lz4 (sensor recordings) are the same case: GStreamer and others load
# the system's copies. Highway (the SIMD kernels, simd/) too: other libraries
# bring their own.
#
# Only these: excluding every archive would also hide the symbols SDL reaches
# libdecor through, which breaks linking against this library.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhEngine PRIVATE
        "LINKER:--exclude-libs,libxkbcommon.a"
        "LINKER:--exclude-libs,libxkbcommon-x11.a"
        "LINKER:--exclude-libs,libxkbregistry.a"
        "LINKER:--exclude-libs,libzstd.a"
        "LINKER:--exclude-libs,liblz4.a"
        "LINKER:--exclude-libs,libhwy.a")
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

# On Linux/Wayland, SDL3 requires libdecor for window decorations
if(UNIX AND NOT APPLE)
    find_library(PH_LIBDECOR_LIBRARY NAMES decor-0)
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
        $<$<BOOL:${PH_LIBDECOR_LIBRARY}>:${PH_LIBDECOR_LIBRARY}>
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
    target_link_libraries(PhEngine PRIVATE
        "-framework AppKit"
        "-framework QuartzCore"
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
install(FILES ${SHADER_BINARIES}
    DESTINATION "${PH_INSTALL_DIR}/shader"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

# Export compile commands for IDE support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PH_ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
