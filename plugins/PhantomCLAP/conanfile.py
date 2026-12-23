from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomCLAPConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Headers only (MIT). The recipe is the plugin's own (conan/recipes/clap):
    # it is not on conan-center.
    def requirements(self):
        self.requires("clap/1.2.11")

    def generate(self):
        CMakeDeps(self).generate()
