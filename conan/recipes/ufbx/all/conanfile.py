import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center, and it has no build of its own: ufbx is ufbx.c and
# ufbx.h. The CMakeLists here builds those two.
class UfbxConan(ConanFile):
    name = "ufbx"
    description = "Single source file FBX loader"
    topics = ("fbx", "3d", "model", "loader")
    homepage = "https://github.com/ufbx/ufbx"
    license = "MIT OR Unlicense"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # A DLL build would need ufbx_abi / ufbx_abi_data spelled out on both
    # sides; nothing here wants one.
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
        tc.cache_variables["UFBX_SRC_DIR"] = self.source_folder.replace("\\", "/")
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
        self.cpp_info.set_property("cmake_file_name", "ufbx")
        self.cpp_info.set_property("cmake_target_name", "ufbx::ufbx")
        self.cpp_info.libs = ["ufbx"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
