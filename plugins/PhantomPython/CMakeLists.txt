cmake_minimum_required(VERSION 3.16)

project(PhantomPython)

ph_plugin_begin(Python)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Python REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)

ph_add_plugin(Python
    LINK Python::Python pybind11::embed
    INCLUDE ${Python_INCLUDE_DIRS})
