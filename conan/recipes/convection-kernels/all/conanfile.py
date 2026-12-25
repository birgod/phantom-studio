import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, replace_in_file

required_conan_version = ">=2.1"


# Not on conan-center, and its build is a Visual Studio project. The CMakeLists
# here builds the kernels; the engine takes BC6H from them.
class ConvectionKernelsConan(ConanFile):
    name = "convection-kernels"
    description = "Encoders for BC6H, BC7, BC1-BC5 and ETC textures"
    topics = ("texture", "compression", "bc6h", "hdr")
    homepage = "https://github.com/elasota/ConvectionKernels"
    license = "MIT"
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
        # A block of BC6H starts as its header alone: what comes after it was
        # whatever the memory held, and the indices were added to that.
        replace_in_file(
            self,
            os.path.join(self.source_folder, "ConvectionKernels_BC67.cpp"),
            "m_offset = bits;",
            "for (int i = (bits + 31) / 32; i < 4; i++) m_vector[i] = 0; m_offset = bits;",
        )
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(self, "LICENSE.txt", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "convection-kernels")
        self.cpp_info.set_property("cmake_target_name", "convection-kernels::convection-kernels")
        self.cpp_info.libs = ["convection-kernels"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
