import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# conan-center stops at the C++ 2.x. v3 is a rewrite in C: tiny_gltf_v3.c, its
# header and the JSON parser it includes. Upstream's CMake installs the sources
# rather than building them, so the CMakeLists here builds the library.
class TinyGltfConan(ConanFile):
    name = "tinygltf"
    description = "glTF 2.0 loader and writer in C"
    topics = ("gltf", "3d", "model", "loader")
    homepage = "https://github.com/syoyo/tinygltf"
    license = "MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    package_type = "static-library"
    languages = "C"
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
        tc.cache_variables["TINYGLTF_SRC_DIR"] = self.source_folder.replace("\\", "/")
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
        self.cpp_info.set_property("cmake_file_name", "tinygltf")
        self.cpp_info.set_property("cmake_target_name", "tinygltf::tinygltf")
        self.cpp_info.libs = ["tinygltf"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
