import os

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# conan-center stops at 2.1.3. This is its recipe as is: the C++ library is the
# header-only cpp/mcap of the monorepo's releases/cpp/v* tags.
class McapConan(ConanFile):
    name = "mcap"
    description = (
        "MCAP is a modular, performant, and serialization-agnostic container file format for pub/sub messages, "
        "primarily intended for use in robotics applications."
    )
    license = "MIT"
    homepage = "https://github.com/foxglove/mcap"
    topics = ("serialization", "deserialization", "recording", "header-only")
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    @property
    def _source_package_path(self):
        return os.path.join(self.source_folder, "cpp", "mcap")

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires("lz4/[>=1.9.4 <2]")
        self.requires("zstd/[>=1.5 <1.6]")

    def package_id(self):
        self.info.clear()

    def validate(self):
        check_min_cppstd(self, 17)

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "LICENSE", src=self._source_package_path, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*", src=os.path.join(self._source_package_path, "include"), dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "mcap")
        self.cpp_info.set_property("cmake_target_name", "mcap::mcap")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
