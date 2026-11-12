from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomBox2DConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The recipe is the plugin's own (conan/recipes/box2d): conan-center's stops
    # at 3.1.1. A C library, linked in statically.
    def requirements(self):
        self.requires("box2d/3.2.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
