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
        self.requires("libjpeg-turbo/3.2.1")
        self.requires("libpng/1.6.59")
        self.requires("libyuv/1985")
        self.requires("tinygltf/3.0.1")
        self.requires("nlohmann_json/3.12.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("yaml-cpp/0.9.0")
        self.requires("pugixml/1.16")
        self.requires("freetype/2.15.0")
        self.requires("fontconfig/2.18.4")
        self.requires("spdlog/1.17.0")
        self.requires("mbedtls/4.2.0")
        self.requires("cpp-httplib/0.67.0")
        self.requires("miniaudio/0.11.26")
        self.requires("ufbx/0.23.1")
        self.requires("libtess2/cci.20251015")
        self.requires("meshoptimizer/1.3")
        self.requires("mcap/2.2.0")
        # Forced: conancenter's mcap asks for [>=1.5 <1.6]; it uses only the stable API.
        self.requires("zstd/1.6.0", force=True)
        self.requires("lz4/1.11.1")
        self.requires("highway/1.4.0")
        if not self.options.use_system_sdl:
            self.requires("sdl/3.4.20")

    def configure(self):
        self.options["libyuv"].with_jpeg = "libjpeg-turbo"
        self.options["spdlog"].use_std_fmt = True
        if not self.options.use_system_sdl:
            self.options["sdl"].audio = False
            self.options["sdl"].opengl = False
            self.options["sdl"].opengles = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
