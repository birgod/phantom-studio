cmake_minimum_required(VERSION 3.27)

project(PhantomKimodo)

ph_plugin_begin(Kimodo)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(kimodo-cpp CONFIG REQUIRED)

ph_add_plugin(Kimodo
    LINK kimodo-cpp::kimodo-cpp)

# kimodo.cpp carries its own GGML, as llama.cpp and whisper.cpp do; keep each
# plugin's copy to itself rather than exporting them under the same names.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomKimodo PRIVATE "LINKER:--exclude-libs,ALL")
endif()
