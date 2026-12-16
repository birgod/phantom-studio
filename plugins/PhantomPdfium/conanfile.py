from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomPdfiumConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/pdfium): pdfium-binaries'
        # prebuilt libraries, in place of conan-center's 2021 source build.
        self.requires("pdfium/8206")

    def generate(self):
        CMakeDeps(self).generate()
