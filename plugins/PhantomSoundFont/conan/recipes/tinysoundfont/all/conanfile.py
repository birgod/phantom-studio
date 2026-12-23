import os

from conan import ConanFile
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center, and it has no releases: a single header.
class TinySoundFontConan(ConanFile):
    name = "tinysoundfont"
    description = "SoundFont2 synthesizer library in a single C/C++ file"
    license = "MIT"
    homepage = "https://github.com/schellingb/TinySoundFont"
    topics = ("soundfont", "sf2", "synthesizer", "midi", "header-only")
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    def package_id(self):
        self.info.clear()

    def layout(self):
        basic_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "tsf.h", src=self.source_folder, dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "tinysoundfont")
        self.cpp_info.set_property("cmake_target_name", "tinysoundfont::tinysoundfont")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
