cmake_minimum_required(VERSION 3.27)

project(PhantomLlama)

ph_plugin_begin(Llama)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The conan-center recipe names the package and its libraries as upstream
# does: find_package(llama), llama (which brings ggml) and llama-common (the
# chat templates in chat.h).
find_package(llama CONFIG REQUIRED)

ph_add_plugin(Llama
    LINK llama llama-common)

# llama.cpp carries its own ggml, as whisper.cpp does; keep each plugin's copy
# to itself rather than exporting both under the same names.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomLlama PRIVATE "LINKER:--exclude-libs,ALL")
endif()
