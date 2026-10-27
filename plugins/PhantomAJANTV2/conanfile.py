from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomAJANTV2Conan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin. The recipe is the plugin's own
    # (conan/recipes/libajantv2): conan-center does not carry it.
    def requirements(self):
        self.requires("libajantv2/18.0.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
