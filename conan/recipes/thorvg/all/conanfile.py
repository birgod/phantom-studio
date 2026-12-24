import os

from conan import ConanFile
from conan.tools.files import (
    apply_conandata_patches,
    copy,
    export_conandata_patches,
    get,
    load,
    rename,
    rmdir,
    save,
)
from conan.tools.layout import basic_layout
from conan.tools.meson import Meson, MesonToolchain
from conan.tools.microsoft import is_msvc

required_conan_version = ">=2.1"


# Reads Lottie files and works out what they show at a time. It draws nothing:
# there is no raster engine in it, the shapes are taken from the tree of its
# paints and drawn by the engine (PhVectorRenderer2d).
#
# Two targets:
#   thorvg::thorvg    the public API
#   thorvg::internal  the headers of that tree. Trimmed paths, blend modes and
#                     effects have no getters, so what includes these has to be
#                     looked at with every new version.
class ThorvgConan(ConanFile):
    name = "thorvg"
    description = "Vector graphics library, here for playing Lottie animations"
    topics = ("lottie", "animation", "vector-graphics")
    homepage = "https://github.com/thorvg/thorvg"
    # ThorVG and RapidJSON; JerryScript, which runs expressions; LodePNG
    license = "MIT AND Apache-2.0 AND Zlib"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # A DLL would not export the internals.
    package_type = "static-library"
    languages = "C++"

    def export_sources(self):
        export_conandata_patches(self)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        basic_layout(self, src_folder="src")

    def build_requirements(self):
        self.tool_requires("meson/[>=1.2.3 <2]")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def generate(self):
        tc = MesonToolchain(self)
        tc.project_options["engines"] = []
        tc.project_options["loaders"] = ["lottie", "ttf", "otf", "png", "jpg"]
        tc.project_options["extra"] = ["lottie_exp"]
        tc.project_options["bindings"] = []
        tc.project_options["threads"] = True
        tc.project_options["simd"] = False
        # Its own PNG and JPEG readers, not whatever this machine has.
        tc.project_options["static"] = True
        tc.generate()

    def build(self):
        meson = Meson(self)
        meson.configure()
        meson.build()

    def package(self):
        licenses = os.path.join(self.package_folder, "licenses")
        lottie = os.path.join(self.source_folder, "src", "modules", "lottie")
        copy(self, "LICENSE", src=self.source_folder, dst=licenses)
        for name, folder in (("jerryscript", os.path.join("jerryscript", "jerry-core")), ("rapidjson", "rapidjson")):
            copy(self, "LICENSE", src=os.path.join(lottie, folder), dst=os.path.join(licenses, name))
        # LodePNG's is only in its source.
        lodepng = load(self, os.path.join(self.source_folder, "src", "modules", "png", "static", "tvgLodePng.cpp"))
        start = lodepng.index("LodePNG version")
        save(self, os.path.join(licenses, "lodepng", "LICENSE"), lodepng[start : lodepng.index("*/", start)])

        Meson(self).install()
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        if is_msvc(self):
            lib = os.path.join(self.package_folder, "lib")
            rename(self, os.path.join(lib, "libthorvg-1.a"), os.path.join(lib, "thorvg-1.lib"))

        internal = os.path.join(self.package_folder, "include", "thorvg-internal")
        copy(self, "config.h", src=self.build_folder, dst=internal)
        for folder in ("common", "renderer"):
            copy(self, "*.h", src=os.path.join(self.source_folder, "src", folder), dst=internal, excludes="*/*")
        # For an application's own reader of fonts (SfntReader::make).
        copy(self, "tvgSfntReader.h", src=os.path.join(self.source_folder, "src", "modules", "sfnt"), dst=internal)

    def package_info(self):
        thorvg = self.cpp_info.components["thorvg"]
        thorvg.set_property("cmake_target_name", "thorvg::thorvg")
        thorvg.includedirs = [os.path.join("include", "thorvg-1")]
        thorvg.libs = ["thorvg-1"]
        thorvg.defines = ["TVG_STATIC"]
        if self.settings.os in ("Linux", "FreeBSD"):
            thorvg.system_libs = ["m", "pthread"]

        internal = self.cpp_info.components["internal"]
        internal.set_property("cmake_target_name", "thorvg::internal")
        internal.includedirs = [os.path.join("include", "thorvg-internal")]
        internal.requires = ["thorvg"]
        if self.settings.os == "Windows":
            # They use std::min after windows.h.
            internal.defines = ["NOMINMAX"]
