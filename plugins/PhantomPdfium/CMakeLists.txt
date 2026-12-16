cmake_minimum_required(VERSION 3.27)

project(PhantomPdfium)

ph_plugin_begin(Pdfium)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(pdfium CONFIG REQUIRED)

# The library is vendored beside the module.
ph_add_plugin(Pdfium
    LINK pdfium::pdfium
    RUNTIME_DIRS "${PDFIUM_LIBRARY_DIR}")
