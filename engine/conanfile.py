from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_sdl": [True, False]
    }
    default_options = {
        "use_system_sdl": False
    }

    def requirements(self):
        self.requires("eigen/5.0.1")
        self.requires("onetbb/2022.2.0")
        self.requires("stb/cci.20240531")
        if not self.options.use_system_sdl:
            self.requires("sdl/3.2.20")

    def configure(self):
        if not self.options.use_system_sdl:
            self.options["sdl"].pulseaudio = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
