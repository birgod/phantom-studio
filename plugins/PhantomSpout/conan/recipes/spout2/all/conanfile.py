import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center. Only SpoutDX (Direct3D 11) is packaged, built by the
# CMakeLists here: the SDK's own forces the static CRT onto everything.
class Spout2Conan(ConanFile):
    name = "spout2"
    description = "Spout: real-time sharing of Direct3D 11 textures between Windows applications"
    topics = ("spout", "video", "texture-sharing", "directx")
    homepage = "https://github.com/leadedge/Spout2"
    license = "BSD-2-Clause"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
    }
    default_options = {
        "shared": False,
    }
    package_type = "library"
    languages = "C++"
    exports_sources = "CMakeLists.txt"

    def validate(self):
        if self.settings.os != "Windows":
            raise ConanInvalidConfiguration("Spout is Windows only")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["SPOUT2_SRC_DIR"] = self.source_folder.replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "spout2")
        self.cpp_info.set_property("cmake_target_name", "Spout2::SpoutDX")
        self.cpp_info.libs = ["SpoutDX"]
        self.cpp_info.system_libs = [
            "d3d11", "dxgi", "winmm", "advapi32", "comctl32", "shell32", "version", "psapi",
        ]
        if self.options.shared:
            self.cpp_info.defines = ["SPOUT_IMPORT_DLL"]
