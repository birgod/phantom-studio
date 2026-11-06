import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import (
    apply_conandata_patches,
    copy,
    export_conandata_patches,
    get,
)

required_conan_version = ">=2.1"


# Not on conan-center, and its last release is older than the C1 support, so
# this takes a commit of master. Only the SDK under sdk/ is built: it is
# BSD-2-Clause, whereas the demo applications under app/ are GPLv3 and are
# neither built nor packaged. The CMakeLists here does that, its own build
# being a Makefile and Visual Studio solutions.
class RplidarSdkConan(ConanFile):
    name = "rplidar_sdk"
    description = "Slamtec RPLIDAR SDK: A, S, C and T series 2D LiDARs"
    topics = ("lidar", "slamtec", "rplidar")
    homepage = "https://github.com/Slamtec/rplidar_sdk"
    license = "BSD-2-Clause"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    package_type = "static-library"
    languages = "C++"

    def export_sources(self):
        copy(self, "CMakeLists.txt", src=self.recipe_folder,
             dst=self.export_sources_folder)
        export_conandata_patches(self)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["RPLIDAR_SDK_DIR"] = os.path.join(
            self.source_folder, "sdk"
        ).replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(
            self,
            "LICENSE",
            src=self.source_folder,
            dst=os.path.join(self.package_folder, "licenses"),
        )
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "rplidar_sdk")
        self.cpp_info.set_property("cmake_target_name", "rplidar_sdk::rplidar_sdk")
        self.cpp_info.includedirs = ["include/rplidar_sdk"]
        self.cpp_info.libs = ["sl_lidar_sdk"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread", "rt"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["ws2_32", "winmm"]
