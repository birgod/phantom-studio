cmake_minimum_required(VERSION 3.16)

project(PhantomWhisper)

ph_plugin_begin(Whisper)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(whisper-cpp CONFIG REQUIRED)

ph_add_plugin(Whisper
    LINK whisper-cpp::whisper-cpp)

# whisper.cpp carries its own ggml, as llama.cpp does; keep each plugin's copy
# to itself rather than exporting both under the same names.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomWhisper PRIVATE "LINKER:--exclude-libs,ALL")
endif()
