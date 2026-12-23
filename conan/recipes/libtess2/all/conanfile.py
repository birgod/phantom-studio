import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get

required_conan_version = ">=2.1"


# Not on conan-center, and its builds (premake, Bazel) are not ones used here:
# the CMakeLists here builds Source/*.c. Patched to double precision: TESSreal
# is a double here, also in the points given to tessAddContour, which takes any
# pointer.
class LibTess2Conan(ConanFile):
    name = "libtess2"
    description = "Polygon tesselator, a refactored version of the SGI GLU tesselator"
    topics = ("tessellation", "polygon", "triangulation", "glu")
    homepage = "https://github.com/memononen/libtess2"
    license = "SGI-B-2.0"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # The header has no export macros, so a DLL would export nothing.
    package_type = "static-library"
    languages = "C"
    exports_sources = "CMakeLists.txt"

    def export_sources(self):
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
        tc.cache_variables["LIBTESS2_SRC_DIR"] = self.source_folder.replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(self, "LICENSE.txt", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "libtess2")
        self.cpp_info.set_property("cmake_target_name", "libtess2::libtess2")
        self.cpp_info.libs = ["tess2"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
