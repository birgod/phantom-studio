cmake_minimum_required(VERSION 3.16)

project(PhantomONNXRuntime)

ph_plugin_begin(ONNXRuntime)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(onnxruntime CONFIG REQUIRED)

ph_add_plugin(ONNXRuntime
    LINK onnxruntime::onnxruntime)
