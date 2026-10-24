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
        self.requires("libjpeg-turbo/3.1.4.1")
        self.requires("libpng/1.6.59")
        self.requires("libyuv/1892")
        self.requires("tinygltf/2.9.7")
        self.requires("tomlplusplus/3.4.0")
        self.requires("yaml-cpp/0.9.0")
        self.requires("pugixml/1.16")
        self.requires("freetype/2.15.0")
        self.requires("fontconfig/2.17.1")
        self.requires("spdlog/1.17.0")
        self.requires("mbedtls/3.6.7")
        self.requires("cpp-httplib/0.62.0")
        self.requires("miniaudio/0.11.25")
        if not self.options.use_system_sdl:
            self.requires("sdl/3.4.18")

    def configure(self):
        self.options["libyuv"].with_jpeg = "libjpeg-turbo"
        self.options["tinygltf"].stb_image = False
        self.options["tinygltf"].stb_image_write = False
        self.options["spdlog"].use_std_fmt = True
        self.options["cpp-httplib"].with_mbedtls = True
        if not self.options.use_system_sdl:
            # Sound goes through miniaudio; SDL's audio would be a second
            # device layer nobody opens, and it brings ALSA into the graph.
            self.options["sdl"].audio = False
            self.options["sdl"].opengl = False
            self.options["sdl"].opengles = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
