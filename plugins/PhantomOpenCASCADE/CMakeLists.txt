cmake_minimum_required(VERSION 3.27)

project(PhantomOpenCASCADE CXX)

ph_plugin_begin(OpenCASCADE)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# OCCT is LGPL, so it stays shared libraries the plugin links and ships beside
# it, never absorbed.
find_package(OpenCASCADE CONFIG REQUIRED)

# RUNTIME_DIRS is what vendors OCCT's DLLs on Windows, where no rpath leads the
# bundler to them.
ph_add_plugin(OpenCASCADE
    LINK OpenCASCADE::OpenCASCADE
    RUNTIME_DIRS ${opencascade_BIN_DIRS_RELEASE})
