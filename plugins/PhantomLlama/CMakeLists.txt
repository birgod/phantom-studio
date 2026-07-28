cmake_minimum_required(VERSION 3.16)

project(PhantomLlama)

ph_plugin_begin(Llama)

if(USE_CONAN)
    conan_install()
endif()

# Target/name confirmed against the conan-center llama-cpp recipe.
find_package(llama-cpp CONFIG REQUIRED)

ph_add_plugin(Llama
    LINK llama-cpp::llama-cpp)
