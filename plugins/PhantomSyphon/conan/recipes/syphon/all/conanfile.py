import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center, and it builds only as Syphon.framework, from Xcode. The
# CMakeLists here builds the framework's core as a plain library.
class SyphonConan(ConanFile):
    name = "syphon"
    description = "Share frames between applications on macOS through IOSurface"
    topics = ("syphon", "video", "texture-sharing", "iosurface", "macos")
    homepage = "https://github.com/Syphon/Syphon-Framework"
    license = "BSD-2-Clause"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
        # Objective-C classes are one namespace per process, whatever image
        # they are in: another copy of Syphon loaded beside this one makes the
        # runtime pick one class of each name for both. A prefix gives this
        # copy's classes names of their own, in the library and in its users.
        "class_prefix": [None, "ANY"],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
        "class_prefix": None,
    }
    package_type = "library"
    languages = "C"
    exports_sources = "CMakeLists.txt"

    _classes = (
        "SyphonCFMessageReceiver",
        "SyphonCFMessageSender",
        "SyphonClientBase",
        "SyphonClientConnectionManager",
        "SyphonMessageQueue",
        "SyphonMessageReceiver",
        "SyphonMessageSender",
        "SyphonServerBase",
        "SyphonServerConnectionManager",
        "SyphonServerDirectory",
    )

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def validate(self):
        if self.settings.os != "Macos":
            raise ConanInvalidConfiguration("Syphon is macOS only")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    @property
    def _class_renames(self):
        prefix = self.options.class_prefix
        if not prefix:
            return {}
        return {name: f"{prefix}{name}" for name in self._classes}

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["SYPHON_SRC_DIR"] = self.source_folder.replace("\\", "/")
        for name, renamed in self._class_renames.items():
            tc.preprocessor_definitions[name] = renamed
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        copy(self, "License.txt", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "syphon")
        self.cpp_info.set_property("cmake_target_name", "syphon::syphon")
        self.cpp_info.libs = ["syphon"]
        self.cpp_info.frameworks = ["Foundation", "Cocoa", "IOSurface", "CoreVideo"]
        self.cpp_info.defines = [f"{name}={renamed}" for name, renamed in self._class_renames.items()]
