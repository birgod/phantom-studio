from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_qt": [True, False],
        "build_tests": [True, False]
    }
    default_options = {
        "use_system_qt": True,
        "build_tests": True
    }

    def requirements(self):
        self.requires("eigen/3.4.0")
        self.requires("onetbb/2022.2.0")
        self.requires("stb/cci.20240531")
        self.requires("sdl/3.2.20")

        if not self.options.use_system_qt:
            self.requires("qt/6.8.3")
            self.requires("xkbcommon/1.5.0", override=True)

        if self.options.build_tests:
            self.requires("gtest/1.17.0")

    def configure(self):
        self.settings.compiler.cppstd = "20"

        if not self.options.use_system_qt:
            self.options["qt"].shared = True
            self.options["qt"].qtdeclarative = True

        self.options["sdl"].pulseaudio = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
