import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center, which may not carry it: under Steinberg's own licence the
# SDK may not be redistributed, so the package is made here, from Steinberg's
# download, and never uploaded. Only the driver interface and the types it
# speaks are packaged; the SDK's host and driver samples are not.
class AsioSdkConan(ConanFile):
    name = "asiosdk"
    description = "Steinberg ASIO SDK: the interface of ASIO audio drivers"
    topics = ("asio", "audio", "driver", "windows")
    homepage = "https://www.steinberg.net/developers/"
    license = ("LicenseRef-Steinberg-ASIO", "GPL-3.0-only")
    settings = "os"
    package_type = "header-library"
    no_copy_source = True
    upload_policy = "skip"

    def validate(self):
        if self.settings.os != "Windows":
            raise ConanInvalidConfiguration("ASIO is Windows only")

    def layout(self):
        basic_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package_id(self):
        self.info.clear()

    # No licenses/: what is there is copied into the distribution (see
    # tools/licenses/collect.py), and nothing of the SDK may be. Which of its
    # licences a build is made under is the builder's to settle with Steinberg.
    def package(self):
        for header in ("iasiodrv.h", "asio.h", "asiosys.h"):
            copy(self, header,
                 src=os.path.join(self.source_folder, "common"),
                 dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "asiosdk")
        self.cpp_info.set_property("cmake_target_name", "asiosdk::asiosdk")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
