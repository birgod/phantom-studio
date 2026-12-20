import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get, save

required_conan_version = ">=2.1"


# PDFium as bblanchon/pdfium-binaries builds it for every platform from
# Chromium's tree (the build of the release is the version), in place of
# conan-center's 95 (2021), which builds it from source with its own
# freetype, libjpeg, openjpeg, lcms and icu. conandata.yml is written by
# ../update.py.
#
# Only the C API is used across the library's boundary, so it links with any
# compiler; the library holds its dependencies inside.
class PdfiumConan(ConanFile):
    name = "pdfium"
    description = "PDFium (bblanchon/pdfium-binaries' prebuilt libraries)"
    topics = ("pdf",)
    url = "https://github.com/bblanchon/pdfium-binaries"
    homepage = "https://pdfium.googlesource.com/pdfium/"
    license = "BSD-3-Clause"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def _source(self):
        return (self.conan_data["sources"][self.version]
                .get(str(self.settings.os), {})
                .get(str(self.settings.arch)))

    def validate(self):
        if not self._source():
            raise ConanInvalidConfiguration(
                f"pdfium-binaries {self.version} has no build for "
                f"{self.settings.os}/{self.settings.arch}")

    def package_id(self):
        # A download: one package whatever the compiler and build type.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        get(self, **self._source())

    def package(self):
        src = self.build_folder
        dst = self.package_folder
        copy(self, "LICENSE", src, os.path.join(dst, "licenses"))
        copy(self, "*", os.path.join(src, "licenses"),
             os.path.join(dst, "licenses"))
        copy(self, "*.h", os.path.join(src, "include"),
             os.path.join(dst, "include"))
        lib = os.path.join(dst, "lib")
        for pattern in ("*.so", "*.dylib", "*.lib"):
            copy(self, pattern, os.path.join(src, "lib"), lib)
        # Windows keeps the DLL in bin/; beside the import library, as the
        # plugin's RUNTIME_DIRS looks for it.
        copy(self, "*.dll", os.path.join(src, "bin"), lib)
        # Where the library is, for the consumer to ship it beside a plugin.
        save(self, os.path.join(dst, "share", "cmake", "pdfium-paths.cmake"),
             'set(PDFIUM_LIBRARY_DIR "${CMAKE_CURRENT_LIST_DIR}/../../lib")\n')

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "pdfium")
        self.cpp_info.set_property("cmake_target_name", "pdfium::pdfium")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("share", "cmake", "pdfium-paths.cmake")])
        self.cpp_info.libs = ["pdfium.dll" if self.settings.os == "Windows"
                              else "pdfium"]
        if self.settings.os == "Windows":
            self.cpp_info.bindirs = ["lib"]
        if self.settings.os == "Macos":
            # The dylib exports a C++ runtime of its own (__cxa_throw, void's
            # typeinfo), and a symbol binds to the first library that has it.
            # The system's goes first: with PDFium's, a type or an exception
            # is not the one the engine knows.
            self.cpp_info.sharedlinkflags = ["-lc++abi"]
            self.cpp_info.exelinkflags = ["-lc++abi"]
