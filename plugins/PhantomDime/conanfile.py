from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomDimeConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Static, absorbed into the plugin: the converter's tessellation functions
    # are reached by symbol, and a shared build does not export them.
    default_options = {
        "dime/*:shared": False,
        "dime/*:fPIC": True,
    }

    def requirements(self):
        self.requires("dime/0.9.1")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
