# HLSL shaders compiled for the platform's GPU backend: SPIR-V on Linux, DXIL
# on Windows, MSL on Apple (PhGpuShader reads a ".spv" path as the platform's
# own). The engine's and a plugin's alike, so a plugin's shader includes the
# engine's headers (lighting.hlsli) and is built exactly as they are.
#
#   ph_compile_shaders(<target>
#       SOURCE_DIR <dir>          every *.hlsl in it, but the variant sources
#       OUTPUT_DIR <dir>
#       [INCLUDE_DIRS <dir>...]   searched after SOURCE_DIR (by shadercross,
#                                 only the first)
#       [VARIANTS "<output name>|<source file>|<space-separated defines>"...])
#
# A variant source is compiled only as its variants. The output names its
# stage: "*.vert", "*.frag" or "*.comp". Needs the compiler the engine found
# (PH_DXC_EXECUTABLE, or the vendored shadercross target).
function(ph_compile_shaders TARGET_NAME)
    cmake_parse_arguments(ARG "" "SOURCE_DIR;OUTPUT_DIR" "INCLUDE_DIRS;VARIANTS"
                          ${ARGN})

    file(GLOB SOURCES CONFIGURE_DEPENDS ${ARG_SOURCE_DIR}/*.hlsl)
    # Neither compiler reports what a shader pulled in, so every header is a
    # dependency of every shader.
    set(INCLUDES)
    foreach(DIR ${ARG_SOURCE_DIR} ${ARG_INCLUDE_DIRS})
        file(GLOB DIR_INCLUDES CONFIGURE_DEPENDS ${DIR}/*.hlsli)
        list(APPEND INCLUDES ${DIR_INCLUDES})
    endforeach()

    set(JOBS ${ARG_VARIANTS})
    set(VARIANT_SOURCES)
    foreach(VARIANT IN LISTS ARG_VARIANTS)
        string(REPLACE "|" ";" PARTS "${VARIANT}")
        list(GET PARTS 1 VARIANT_SOURCE)
        list(APPEND VARIANT_SOURCES ${VARIANT_SOURCE})
    endforeach()
    foreach(SOURCE ${SOURCES})
        get_filename_component(FILE ${SOURCE} NAME)
        if(FILE IN_LIST VARIANT_SOURCES)
            continue()
        endif()
        # gizmo.vert.hlsl -> gizmo.vert -> gizmo.vert.spv
        string(REGEX REPLACE "\\.hlsl$" "" NAME ${FILE})
        list(APPEND JOBS "${NAME}|${FILE}|")
    endforeach()

    if(PH_DXC_EXECUTABLE)
        set(COMPILER_DEPENDS)
    elseif(TARGET shadercross)
        set(COMPILER_DEPENDS shadercross)
    else()
        message(FATAL_ERROR "No shader compiler: install `dxc` (PATH) or "
                            "initialize 3rdparty/SDL_shadercross with submodules.")
    endif()

    set(BINARIES)
    foreach(JOB IN LISTS JOBS)
        string(REPLACE "|" ";" PARTS "${JOB}")
        list(GET PARTS 0 NAME)
        list(GET PARTS 1 FILE)
        # A trailing empty field is dropped from a CMake list, so a job with no
        # defines has two parts.
        list(LENGTH PARTS PART_COUNT)
        set(DEFINES)
        if(PART_COUNT GREATER 2)
            list(GET PARTS 2 DEFINE_NAMES)
            string(REPLACE " " ";" DEFINE_NAMES "${DEFINE_NAMES}")
            # -D<name> with no space: dxc and shadercross both accept that
            # spelling, and shadercross accepts only that one.
            foreach(DEFINE IN LISTS DEFINE_NAMES)
                list(APPEND DEFINES "-D${DEFINE}")
            endforeach()
        endif()

        if(NAME MATCHES "\\.vert$")
            set(STAGE vertex)
            set(PROFILE vs_6_0)
        elseif(NAME MATCHES "\\.frag$")
            set(STAGE fragment)
            set(PROFILE ps_6_0)
        elseif(NAME MATCHES "\\.comp$")
            set(STAGE compute)
            set(PROFILE cs_6_0)
        else()
            message(FATAL_ERROR "Unsupported shader name for ${FILE}")
        endif()

        if(WIN32)
            set(DEST DXIL)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.dxil)
        elseif(APPLE)
            set(DEST MSL)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.msl)
        else()
            set(DEST SPIRV)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.spv)
        endif()

        set(SOURCE ${ARG_SOURCE_DIR}/${FILE})
        set(INCLUDE_FLAGS)
        if(PH_DXC_EXECUTABLE)
            # Direct dxc invocation, mirroring shadercross's own DXC arguments.
            set(COMMAND ${PH_DXC_EXECUTABLE} -E main -T ${PROFILE})
            if(NOT WIN32)
                # SPIR-V (Vulkan): HLSL register spaces map straight to
                # descriptor sets, matching SDL GPU's expected layout.
                list(APPEND COMMAND -spirv -fspv-flatten-resource-arrays
                     -fspv-preserve-bindings -fspv-preserve-interface)
            endif()
            foreach(DIR ${ARG_SOURCE_DIR} ${ARG_INCLUDE_DIRS})
                list(APPEND INCLUDE_FLAGS -I ${DIR})
            endforeach()
            list(APPEND COMMAND ${INCLUDE_FLAGS} ${DEFINES} -Fo ${BINARY}
                 ${SOURCE})
        else()
            # shadercross takes one include directory: the shared headers'.
            # A shader's own headers are found beside it, as with dxc.
            if(ARG_INCLUDE_DIRS)
                list(GET ARG_INCLUDE_DIRS 0 INCLUDE_DIR)
            else()
                set(INCLUDE_DIR ${ARG_SOURCE_DIR})
            endif()
            set(INCLUDE_FLAGS --include ${INCLUDE_DIR})
            set(COMMAND $<TARGET_FILE:shadercross> ${SOURCE} --source HLSL
                --dest ${DEST} --stage ${STAGE} --entrypoint main
                ${INCLUDE_FLAGS} ${DEFINES} --output ${BINARY})
        endif()

        add_custom_command(
            OUTPUT ${BINARY}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${ARG_OUTPUT_DIR}
            COMMAND ${COMMAND}
            DEPENDS ${SOURCE} ${INCLUDES} ${COMPILER_DEPENDS}
            COMMENT "Compiling ${DEST} shader: ${NAME}"
        )
        list(APPEND BINARIES ${BINARY})
    endforeach()

    add_custom_target(${TARGET_NAME} ALL DEPENDS ${BINARIES})
    # What it makes, for whatever installs or bundles the files.
    set_target_properties(${TARGET_NAME} PROPERTIES PH_SHADER_BINARIES
                          "${BINARIES}")
endfunction()
