cmake_minimum_required(VERSION 3.27)

project(PhantomCycles CXX)

ph_plugin_begin(Cycles)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(cycles CONFIG REQUIRED)
find_package(OpenImageDenoise CONFIG REQUIRED)

# What OpenImageDenoise opens by itself from beside its library: one for the
# processor and one for the GPU.
file(GLOB PH_OIDN_DEVICES "${openimagedenoise_LIB_DIRS_RELEASE}/libOpenImageDenoise_*.dylib")

ph_add_plugin(Cycles
    LINK cycles::cycles
    RUNTIME_FILES ${PH_OIDN_DEVICES})

# An engine's file and one of Cycles' have different ideas of what a vector is.
set_target_properties(PhantomCycles PROPERTIES PH_NO_SHARED_PCH ON)

# What its kernels are compiled from for the GPU, where they run.
add_custom_command(TARGET PhantomCycles POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${cycles_RES_DIRS_RELEASE}" "$<TARGET_FILE_DIR:PhantomCycles>/cycles"
    COMMENT "Bundling the kernels of Cycles"
    VERBATIM)
