# The CUDA that a CUDA libtorch runs on, for the bundle to carry on Windows,
# where PyTorch's archives have none of it. The engine looks for a plugin's
# libraries beside its module and not on PATH, so a machine having CUDA is not
# enough. From the machine that builds: CUDA of the very version libtorch was
# built with (CUPTI's file name changes with it), its CUPTI, and cuDNN 9.
#
# Sets PH_TORCH_CUDA_DIRS, where the libraries are; PH_TORCH_CUDA_FILES, those
# opened by name rather than linked; and PH_TORCH_CUDA_LICENSES. All empty,
# with a warning, when something is missing: the build is good, but its plugin
# does not load until the libraries are put beside it.

set(PH_TORCH_CUDA_DIRS "")
set(PH_TORCH_CUDA_FILES "")
set(PH_TORCH_CUDA_LICENSES "")

if(NOT WIN32 OR NOT TORCH_DEVICE MATCHES "^cu([0-9]+)([0-9])$")
    return()
endif()
set(CUDA_MAJOR "${CMAKE_MATCH_1}")
set(CUDA_MINOR "${CMAKE_MATCH_2}")
file(TO_CMAKE_PATH "$ENV{ProgramFiles}" PROGRAMS)

set(PH_TORCH_CUDA_DIR "" CACHE PATH
    "CUDA to bundle with a CUDA libtorch on Windows (empty: the installed one)")
set(PH_TORCH_CUDNN_DIR "" CACHE PATH
    "Folder of cudnn64_9.dll to bundle with it (empty: the installed one)")

set(CUDA_DIR "${PH_TORCH_CUDA_DIR}")
if(NOT CUDA_DIR)
    # Not looked for at all while it is set, even to nothing.
    unset(CUDA_DIR)
    # The variable is the installer's, one for each version it installed.
    find_path(CUDA_DIR "bin/x64/cublas64_${CUDA_MAJOR}.dll"
        PATHS "$ENV{CUDA_PATH_V${CUDA_MAJOR}_${CUDA_MINOR}}"
              "${PROGRAMS}/NVIDIA GPU Computing Toolkit/CUDA/v${CUDA_MAJOR}.${CUDA_MINOR}"
        NO_CACHE NO_DEFAULT_PATH)
    string(REGEX REPLACE "/$" "" CUDA_DIR "${CUDA_DIR}")
endif()
file(GLOB CUPTI "${CUDA_DIR}/extras/CUPTI/lib/x64/cupti64_*.dll"
                "${CUDA_DIR}/extras/CUPTI/lib64/cupti64_*.dll")

set(CUDNN_DIR "${PH_TORCH_CUDNN_DIR}")
if(NOT CUDNN_DIR)
    # One folder for each CUDA it is built for, of which the major counts.
    file(GLOB CUDNN "${PROGRAMS}/NVIDIA/CUDNN/v9.*/bin/${CUDA_MAJOR}*/x64/cudnn64_9.dll")
    if(CUDNN)
        list(SORT CUDNN COMPARE NATURAL ORDER DESCENDING)
        list(GET CUDNN 0 CUDNN)
        get_filename_component(CUDNN_DIR "${CUDNN}" DIRECTORY)
    endif()
endif()

set(MISSING "")
if(NOT EXISTS "${CUDA_DIR}/bin/x64/cublas64_${CUDA_MAJOR}.dll")
    list(APPEND MISSING "CUDA ${CUDA_MAJOR}.${CUDA_MINOR} (PH_TORCH_CUDA_DIR)")
elseif(NOT CUPTI)
    list(APPEND MISSING "CUPTI (extras/CUPTI in ${CUDA_DIR})")
endif()
if(NOT EXISTS "${CUDNN_DIR}/cudnn64_9.dll")
    list(APPEND MISSING "cuDNN 9 for CUDA ${CUDA_MAJOR} (PH_TORCH_CUDNN_DIR)")
endif()
if(MISSING)
    list(JOIN MISSING ", " MISSING)
    message(WARNING "PhantomTorch: not found: ${MISSING}. The plugin is built "
        "without the CUDA it runs on, and does not load (see its README.md)")
    return()
endif()

list(GET CUPTI 0 CUPTI)
get_filename_component(CUPTI_DIR "${CUPTI}" DIRECTORY)
set(PH_TORCH_CUDA_DIRS "${CUDA_DIR}/bin/x64" "${CUDNN_DIR}" "${CUPTI_DIR}")
# What libtorch links is found from there. The rest is opened by name: cuDNN's
# parts by cuDNN, NVRTC's builtins by NVRTC and nvJitLink by cuSPARSE.
file(GLOB PH_TORCH_CUDA_FILES
    "${CUDNN_DIR}/cudnn*.dll"
    "${CUDA_DIR}/bin/x64/nvrtc-builtins64_*.dll"
    "${CUDA_DIR}/bin/x64/nvJitLink_*.dll")
get_filename_component(CUDNN_ROOT "${CUDNN_DIR}/../../.." ABSOLUTE)
foreach(LICENCE "cuda=${CUDA_DIR}/LICENSE" "cupti=${CUDA_DIR}/extras/CUPTI/LICENSE"
                "cudnn=${CUDNN_ROOT}/LICENSE")
    string(REGEX REPLACE "^[a-z]+=" "" LICENCE_FILE "${LICENCE}")
    if(EXISTS "${LICENCE_FILE}")
        list(APPEND PH_TORCH_CUDA_LICENSES "${LICENCE}")
    endif()
endforeach()
message(STATUS "PhantomTorch bundles CUDA from ${CUDA_DIR} and cuDNN from ${CUDNN_DIR}")
