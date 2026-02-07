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
        self.requires("libjpeg-turbo/3.1.3")
        self.requires("tinygltf/2.9.0")
        self.requires("stb/cci.20240531")
        if not self.options.use_system_sdl:
            self.requires("sdl/3.4.0")

    def configure(self):
        self.options["tinygltf"].stb_image = False
        self.options["tinygltf"].stb_image_write = False
        if not self.options.use_system_sdl:
            self.options["sdl"].pulseaudio = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
