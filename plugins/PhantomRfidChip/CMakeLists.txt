cmake_minimum_required(VERSION 3.16)

project(PhantomRfidChip CXX)

ph_plugin_begin(RfidChip)

if(USE_CONAN)
    conan_install()
endif()

find_package(libusb REQUIRED CONFIG)

ph_add_plugin(RfidChip LINK libusb::libusb)
