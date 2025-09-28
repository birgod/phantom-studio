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
        self.requires("eigen/3.4.0")
        self.requires("onetbb/2022.2.0")
        self.requires("stb/cci.20240531")
        self.requires("sdl/3.2.20")

        if self.options.build_tests:
            self.requires("gtest/1.17.0")

    def configure(self):
        self.settings.compiler.cppstd = "20"

        self.options["sdl"].pulseaudio = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
