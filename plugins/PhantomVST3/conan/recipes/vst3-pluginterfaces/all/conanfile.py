import os

from conan import ConanFile
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center. Its few source files are helpers the plugin does without
# (it defines the interface ids it uses), so this is headers only.
class Vst3PluginterfacesConan(ConanFile):
    name = "vst3-pluginterfaces"
    description = "The interfaces between VST3 plugins and the programs that run them"
    license = "MIT"
    homepage = "https://github.com/steinbergmedia/vst3_pluginterfaces"
    topics = ("audio", "plugin", "synthesizer", "vst3", "header-only")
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
        copy(self, "LICENSE.txt", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        for folder in ("base", "gui", "vst"):
            copy(self, "*.h", src=os.path.join(self.source_folder, folder),
                 dst=os.path.join(self.package_folder, "include", "pluginterfaces", folder))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "vst3-pluginterfaces")
        self.cpp_info.set_property("cmake_target_name", "vst3::pluginterfaces")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
