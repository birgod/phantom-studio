# HLSL shaders compiled for the platform's GPU backend: SPIR-V on Linux, DXIL
# on Windows, MSL on Apple (PhGpuShader reads a ".spv" path as the platform's
# own). The engine's and a plugin's alike, so a plugin's shader includes the
# engine's headers (lighting.hlsli) and is built exactly as they are.
#
#   ph_compile_shaders(<target>
#       SOURCE_DIR <dir>          every *.hlsl in it, but the variant sources
#       OUTPUT_DIR <dir>
#       [INCLUDE_DIRS <dir>...]   only the first is searched: shadercross
#                                 takes one, and a shader's own headers are
#                                 found beside it
#       [VARIANTS "<output name>|<source file>|<space-separated defines>"...])
#
# A variant source is compiled only as its variants. The output names its
# stage: "*.vert", "*.frag" or "*.comp". Runs shadercross::shadercross, which
# the engine finds.
function(ph_compile_shaders TARGET_NAME)
    cmake_parse_arguments(ARG "" "SOURCE_DIR;OUTPUT_DIR" "INCLUDE_DIRS;VARIANTS"
                          ${ARGN})

    file(GLOB SOURCES CONFIGURE_DEPENDS ${ARG_SOURCE_DIR}/*.hlsl)
    # shadercross does not report what a shader pulled in, so every header is a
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

    if(ARG_INCLUDE_DIRS)
        list(GET ARG_INCLUDE_DIRS 0 INCLUDE_DIR)
    else()
        set(INCLUDE_DIR ${ARG_SOURCE_DIR})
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
            # -D<name> with no space: the only spelling shadercross accepts.
            foreach(DEFINE IN LISTS DEFINE_NAMES)
                list(APPEND DEFINES "-D${DEFINE}")
            endforeach()
        endif()

        if(NAME MATCHES "\\.vert$")
            set(STAGE vertex)
        elseif(NAME MATCHES "\\.frag$")
            set(STAGE fragment)
        elseif(NAME MATCHES "\\.comp$")
            set(STAGE compute)
        else()
            message(FATAL_ERROR "Unsupported shader name for ${FILE}")
        endif()

        set(DEST_FLAGS)
        if(WIN32)
            set(DEST DXIL)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.dxil)
            # Straight from HLSL, as dxc compiles it: through SPIR-V, a fragment
            # shader loses the inputs it does not read, and D3D12 then finds its
            # TEXCOORDs in other registers than the vertex shader wrote them to.
            # Vulkan and Metal match by location, so only DXIL is hurt.
            set(DEST_FLAGS --skip-spirv-roundtrip)
        elseif(APPLE)
            set(DEST MSL)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.msl)
        else()
            set(DEST SPIRV)
            set(BINARY ${ARG_OUTPUT_DIR}/${NAME}.spv)
        endif()

        set(SOURCE ${ARG_SOURCE_DIR}/${FILE})
        add_custom_command(
            OUTPUT ${BINARY}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${ARG_OUTPUT_DIR}
            COMMAND shadercross::shadercross ${SOURCE} --source HLSL
                    --dest ${DEST} ${DEST_FLAGS} --stage ${STAGE} --entrypoint main
                    --include ${INCLUDE_DIR} ${DEFINES} --output ${BINARY}
            DEPENDS ${SOURCE} ${INCLUDES} shadercross::shadercross
            COMMENT "Compiling ${DEST} shader: ${NAME}"
        )
        list(APPEND BINARIES ${BINARY})
    endforeach()

    add_custom_target(${TARGET_NAME} ALL DEPENDS ${BINARIES})
    # What it makes, for whatever installs or bundles the files.
    set_target_properties(${TARGET_NAME} PROPERTIES PH_SHADER_BINARIES
                          "${BINARIES}")
endfunction()
