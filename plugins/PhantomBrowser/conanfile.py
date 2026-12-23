from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomBrowserConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The recipe is the plugin's own (conan/recipes/cef): conan-center does not
    # carry it.
    def requirements(self):
        self.requires("cef/156.0.35")

    def generate(self):
        CMakeDeps(self).generate()
