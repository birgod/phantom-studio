from conan import ConanFile
from conan.tools.cmake import CMakeDeps

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("sdl/3.4.22")
        self.requires("eigen/5.0.1")
        self.requires("highway/1.4.0")
        self.requires("spdlog/1.17.0")
        # Forced: conancenter's mcap asks for [>=1.5 <1.6]; it uses only the stable API.
        self.requires("zstd/1.6.0", force=True)
        self.requires("lz4/1.11.1")
        self.requires("miniz/3.1.2")
        self.requires("mcap/2.2.0")
        self.requires("nlohmann_json/3.12.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("yaml-cpp/0.9.0")
        self.requires("pugixml/1.16")
        self.requires("libjpeg-turbo/3.2.2")
        self.requires("libpng/1.6.59")
        self.requires("libwebp/1.6.0")
        self.requires("openexr/3.5.5")
        self.requires("libyuv/2000")
        self.requires("freetype/2.15.0")
        self.requires("harfbuzz/15.2.0")
        self.requires("sheenbidi/3.1.0")
        self.requires("libunibreak/8.0.1")
        self.requires("budoux/0.11.0")
        # Linux uses the system's (engine/CMakeLists.txt says why).
        if self.settings.os != "Linux":
            self.requires("fontconfig/2.19.0")
        else:
            # The library is the machine's, opened where a screen is captured.
            self.requires("pipewire-headers/1.4.9")
        self.requires("libtess2/cci.20251015")
        self.requires("thorvg/1.1.4")
        self.requires("miniaudio/0.11.26")
        self.requires("cpp-httplib/0.73.0")
        self.requires("mbedtls/4.3.0")
        self.requires("ufbx/0.23.1")
        self.requires("tinygltf/3.1.0")
        self.requires("meshoptimizer/1.3")
        self.requires("manifold/4.0.0")
        # What makes and reads the blocks a GPU keeps pictures in.
        self.requires("bc7enc_rdo/cci.20260730")
        self.requires("convection-kernels/cci.20220622")
        self.requires("bcdec/cci.20260902")

    def build_requirements(self):
        self.tool_requires("sdl_shadercross/cci.20261202")

    def configure(self):
        self.options["libyuv"].with_jpeg = "libjpeg-turbo"
        # For OpenEXR, which wants the library alone: the tools bring libtiff,
        # and with it a libjpeg beside libjpeg-turbo.
        self.options["openjph"].with_executables = False
        self.options["openjph"].with_tiff = False
        self.options["spdlog"].use_std_fmt = True
        # It reads the fonts itself (PhFontFace).
        self.options["harfbuzz"].with_freetype = False
        self.options["harfbuzz"].with_glib = False
        self.options["harfbuzz"].with_subset = False
        self.options["sdl"].audio = False
        self.options["sdl"].opengl = False
        self.options["sdl"].opengles = False

    def generate(self):
        deps = CMakeDeps(self)
        deps.build_context_activated = ["sdl_shadercross"]
        deps.build_context_build_modules = ["sdl_shadercross"]
        deps.generate()
