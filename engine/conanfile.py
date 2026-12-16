from conan import ConanFile
from conan.tools.cmake import CMakeDeps

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("eigen/5.0.1")
        self.requires("libjpeg-turbo/3.2.1")
        self.requires("libpng/1.6.59")
        self.requires("libyuv/1993")
        self.requires("tinygltf/3.1.0")
        self.requires("nlohmann_json/3.12.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("yaml-cpp/0.9.0")
        self.requires("pugixml/1.16")
        self.requires("freetype/2.15.0")
        # Linux uses the system's (engine/CMakeLists.txt says why).
        if self.settings.os != "Linux":
            self.requires("fontconfig/2.18.4")
        self.requires("spdlog/1.17.0")
        self.requires("mbedtls/4.2.0")
        self.requires("cpp-httplib/0.71.0")
        self.requires("miniaudio/0.11.26")
        self.requires("ufbx/0.23.1")
        self.requires("libtess2/cci.20251015")
        self.requires("meshoptimizer/1.3")
        self.requires("mcap/2.2.0")
        # Forced: conancenter's mcap asks for [>=1.5 <1.6]; it uses only the stable API.
        self.requires("zstd/1.6.0", force=True)
        self.requires("lz4/1.11.1")
        self.requires("highway/1.4.0")
        # Reads a .phplugin (a zip) to install it.
        self.requires("miniz/3.1.1")
        self.requires("sdl/3.4.22")

    def build_requirements(self):
        # The shader compiler, built once for the build machine (Release,
        # whatever this build's type or sanitizer).
        self.tool_requires("sdl_shadercross/cci.20261202")

    def configure(self):
        self.options["libyuv"].with_jpeg = "libjpeg-turbo"
        self.options["spdlog"].use_std_fmt = True
        self.options["sdl"].audio = False
        self.options["sdl"].opengl = False
        self.options["sdl"].opengles = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.build_context_activated = ["sdl_shadercross"]
        deps.build_context_build_modules = ["sdl_shadercross"]
        deps.generate()
