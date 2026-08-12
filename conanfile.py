from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "build_tests": [True, False]
    }
    default_options = {
        "build_tests": True
    }

    def requirements(self):
        if self.options.build_tests:
            self.requires("gtest/1.18.0")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
