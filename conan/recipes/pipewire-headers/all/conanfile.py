from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get, load, save
from conan.tools.layout import basic_layout
import os

required_conan_version = ">=2.1"


class PipeWireHeadersConan(ConanFile):
    name = "pipewire-headers"
    description = "Headers for talking to PipeWire"
    license = "MIT"
    homepage = "https://pipewire.org"
    topics = ("pipewire", "video", "screencast")
    # Only the headers: the library has to be the machine's own, which finds
    # its modules and speaks to the daemon there. The engine opens it when it
    # is needed, and does without on a machine that has none. (conancenter's
    # recipe builds all of it.)
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def validate(self):
        if self.settings.os != "Linux":
            raise ConanInvalidConfiguration("PipeWire is Linux's")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "COPYING", self.source_folder, os.path.join(self.package_folder, "licenses"))
        include = os.path.join(self.package_folder, "include")
        copy(self, "*.h", os.path.join(self.source_folder, "spa", "include"), include)
        pipewire = os.path.join(self.source_folder, "src", "pipewire")
        copy(self, "*.h", pipewire, os.path.join(include, "pipewire"), excludes="private.h")
        # What upstream's build fills in.
        major, minor, micro = self.version.split(".")
        version = load(self, os.path.join(pipewire, "version.h.in"))
        for name, value in {"VERSION_MAJOR": major, "VERSION_MINOR": minor,
                            "VERSION_MICRO": micro, "API_VERSION": '"0.3"'}.items():
            version = version.replace(f"@PIPEWIRE_{name}@", value)
        save(self, os.path.join(include, "pipewire", "version.h"), version)

    def package_info(self):
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.set_property("cmake_file_name", "pipewire-headers")
        self.cpp_info.set_property("cmake_target_name", "PipeWire::Headers")
