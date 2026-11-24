cmake_minimum_required(VERSION 3.27)

project(PhantomONNXRuntime)

ph_plugin_begin(ONNXRuntime)

# Which ONNX Runtime the recipe fetches: "cpu" or the GPU line NuGet
# publishes ("cuda13" for 1.32; CUDA and cuDNN are not included).
set(PH_ONNXRUNTIME_DEVICE "cpu" CACHE STRING "ONNX Runtime build: cpu or cuda13")

if(PH_USE_CONAN)
    ph_conan_install(OPTIONS "onnxruntime/*:device=${PH_ONNXRUNTIME_DEVICE}")
endif()

find_package(onnxruntime CONFIG REQUIRED)

# The library is vendored beside the module. Its execution providers are
# opened by name at run time (onnxruntime_providers_shared, and in a GPU
# archive _cuda / _tensorrt), so no link names them: runtime files.
file(GLOB ONNXRUNTIME_PROVIDERS
    "${ONNXRUNTIME_LIBRARY_DIR}/*onnxruntime_providers_*${CMAKE_SHARED_LIBRARY_SUFFIX}")

ph_add_plugin(ONNXRuntime
    LINK onnxruntime::onnxruntime
    RUNTIME_DIRS "${ONNXRUNTIME_LIBRARY_DIR}"
    RUNTIME_FILES ${ONNXRUNTIME_PROVIDERS})
