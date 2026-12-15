cmake_minimum_required(VERSION 3.27)

project(PhantomRealsense CXX)

ph_plugin_begin(Realsense)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(realsense2 REQUIRED CONFIG)

# On Windows a DLL has no rpath to say where its dependencies are: without the
# package's bin folder libusb-1.0.dll stays behind and the module fails to load.
ph_add_plugin(Realsense
    LINK librealsense::librealsense
    RUNTIME_DIRS ${libusb_BIN_DIRS_RELEASE})
