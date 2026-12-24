cmake_minimum_required(VERSION 3.27)

project(PhantomTorch)

ph_plugin_begin(Torch)

# Which libtorch the recipe fetches: "cpu" or a GPU line PyTorch publishes for
# the version ("cu132", "cu134", "cu135", "rocm10.1", "rocm10.2" for 2.16).
set(PH_TORCH_DEVICE "cpu" CACHE STRING
    "libtorch build: cpu, cu132, cu134, cu135, rocm10.1 or rocm10.2")

if(PH_USE_CONAN)
    ph_conan_install(OPTIONS "libtorch/*:device=${PH_TORCH_DEVICE}")
endif()

find_package(Torch CONFIG REQUIRED)

# Shared libraries, vendored beside the module. A GPU archive also carries
# libraries libtorch opens by name at run time (on Linux cuDNN's engines and
# NVRTC's builtins), which no link names: those ship as runtime files.
set(TORCH_RUNTIME_FILES "")
if(NOT TORCH_DEVICE STREQUAL "cpu")
    file(GLOB TORCH_RUNTIME_FILES
        "${TORCH_LIBRARY_DIR}/*${CMAKE_SHARED_LIBRARY_SUFFIX}*")
endif()

# Windows' CUDA archives have no CUDA inside: it comes from this machine.
include(cmake/PhTorchCuda.cmake)

ph_add_plugin(Torch
    LINK Torch::Torch
    RUNTIME_DIRS "${TORCH_LIBRARY_DIR}" ${PH_TORCH_CUDA_DIRS}
    RUNTIME_FILES ${TORCH_RUNTIME_FILES} ${PH_TORCH_CUDA_FILES}
    LICENSES ${PH_TORCH_CUDA_LICENSES})

# Bundled again when another CUDA is found, though nothing relinks for it.
set_property(TARGET PhantomTorch APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_BINARY_DIR}/PhantomTorch-bundle-lists.cmake")
