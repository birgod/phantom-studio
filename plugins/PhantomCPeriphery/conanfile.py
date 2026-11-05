from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomCPeripheryConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin. The recipe is the plugin's own
    # (conan/recipes/c-periphery): conan-center does not carry it.
    default_options = {
        "c-periphery/*:shared": False,
        "c-periphery/*:fPIC": True,
    }

    def requirements(self):
        self.requires("c-periphery/2.5.2")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
