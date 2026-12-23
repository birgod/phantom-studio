import os

from conan import ConanFile
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center: headers only.
class ClapConan(ConanFile):
    name = "clap"
    description = "CLever Audio Plug-in: an interface between audio plugins and the programs that run them"
    license = "MIT"
    homepage = "https://github.com/free-audio/clap"
    topics = ("audio", "plugin", "synthesizer", "header-only")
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
        copy(self, "*.h", src=os.path.join(self.source_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "clap")
        self.cpp_info.set_property("cmake_target_name", "clap::clap")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
