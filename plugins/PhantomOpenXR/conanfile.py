from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOpenXRConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The loader recipe is the plugin's own (conan/recipes/openxr-loader): it is
    # not on conan-center.
    default_options = {
        "openxr-loader/*:fPIC": True,
    }

    def requirements(self):
        self.requires("openxr-loader/1.1.65")
        self.requires("vulkan-headers/1.4.357.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
