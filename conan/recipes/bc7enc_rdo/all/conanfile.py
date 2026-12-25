import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center. Its own build makes a command line tool; the CMakeLists
# here builds the two encoders of it, bc7enc (BC7) and rgbcx (BC1-BC5).
class Bc7encRdoConan(ConanFile):
    name = "bc7enc_rdo"
    description = "Encoders for BC7 and BC1-BC5 textures"
    topics = ("texture", "compression", "bc7", "bc5")
    homepage = "https://github.com/richgel999/bc7enc_rdo"
    license = "MIT OR Unlicense"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # The headers have no export macros, so a DLL would export nothing.
    package_type = "static-library"
    languages = "C++"
    exports_sources = "CMakeLists.txt"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["LIBRARY_SRC_DIR"] = self.source_folder.replace("\\", "/")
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
        self.cpp_info.set_property("cmake_file_name", "bc7enc_rdo")
        self.cpp_info.set_property("cmake_target_name", "bc7enc_rdo::bc7enc_rdo")
        self.cpp_info.libs = ["bc7enc_rdo"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
