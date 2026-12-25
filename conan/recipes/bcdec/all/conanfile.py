import os

from conan import ConanFile
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center. One header; who uses it defines BCDEC_IMPLEMENTATION in
# one source.
class BcdecConan(ConanFile):
    name = "bcdec"
    description = "Decoder for BC1-BC7 textures in one header"
    topics = ("texture", "compression", "bc7", "bc6h", "header-only")
    homepage = "https://github.com/iOrange/bcdec"
    license = "MIT OR Unlicense"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "header-library"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "bcdec.h", src=self.source_folder, dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "bcdec")
        self.cpp_info.set_property("cmake_target_name", "bcdec::bcdec")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
