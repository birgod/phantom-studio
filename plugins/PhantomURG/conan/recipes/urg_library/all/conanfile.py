import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center. Only its C library is built: the C++ wrapper adds a class
# over the same calls, and the samples and viewers want Qt and SDL. The
# CMakeLists here does that, its own build being a Makefile and Visual Studio
# solutions.
class UrgLibraryConan(ConanFile):
    name = "urg_library"
    description = "Library for Hokuyo 2D LiDARs speaking SCIP 2.0"
    topics = ("lidar", "hokuyo", "urg", "scip")
    homepage = "https://github.com/UrgNetwork/urg_library"
    license = "BSD-2-Clause"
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
        tc.cache_variables["URG_SRC_DIR"] = os.path.join(
            self.source_folder, "current"
        ).replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(
            self,
            "COPYRIGHT.txt",
            src=os.path.join(self.source_folder, "current"),
            dst=os.path.join(self.package_folder, "licenses"),
        )
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "urg_library")
        self.cpp_info.set_property("cmake_target_name", "urg_library::urg_library")
        self.cpp_info.includedirs = ["include/urg_c"]
        self.cpp_info.libs = ["urg_c"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["ws2_32", "setupapi"]
