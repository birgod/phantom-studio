import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center, and it has no releases or build: the reference HAP codec
# is hap.c and hap.h. The CMakeLists here builds those two.
class HapConan(ConanFile):
    name = "hap"
    description = "Reference encoder and decoder for the HAP video codecs"
    topics = ("hap", "video", "codec", "dxt")
    homepage = "https://github.com/Vidvox/hap"
    license = "BSD-2-Clause"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
    }
    package_type = "library"
    languages = "C"
    exports_sources = "CMakeLists.txt"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def requirements(self):
        self.requires("snappy/1.2.1")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["HAP_SRC_DIR"] = self.source_folder.replace("\\", "/")
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "hap")
        self.cpp_info.set_property("cmake_target_name", "hap::hap")
        self.cpp_info.libs = ["hap"]
        self.cpp_info.requires = ["snappy::snappy"]
