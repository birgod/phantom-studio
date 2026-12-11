import os

from conan import ConanFile
from conan.tools.files import copy, get, replace_in_file
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# Not on conan-center. Header only: the driver is templates over the point
# type, so there is nothing to build. Its compile-time switches (PCAP, DIFOP
# parsing, epoll ...) are the consumer's to set -- they change what the
# headers compile into, not what this package holds.
class RsDriverConan(ConanFile):
    name = "rs_driver"
    description = "RoboSense LiDAR driver: packet reception and decoding"
    topics = ("lidar", "robosense", "point-cloud")
    homepage = "https://github.com/RoboSense-LiDAR/rs_driver"
    license = "BSD-3-Clause"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "header-library"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        # macOS has no recvmmsg: the loop over recvmsg the driver keeps for
        # QNX stands in, which it ships turned off.
        unix = os.path.join(self.source_folder, "src", "rs_driver", "driver",
                            "input", "unix")
        shim = os.path.join(unix, "qnx_recvmmsg.hpp")
        replace_in_file(self, shim, "#ifdef __QNX__",
                        "#if defined(__QNX__) || defined(__APPLE__)")
        replace_in_file(self, shim, "#if 0", "#ifdef __APPLE__")
        replace_in_file(self, os.path.join(unix, "input_sock_select.hpp"),
                        "#include <rs_driver/driver/input/input.hpp>",
                        "#ifdef __APPLE__\n"
                        "#include <rs_driver/driver/input/unix/qnx_recvmmsg.hpp>\n"
                        "#endif\n"
                        "#include <rs_driver/driver/input/input.hpp>")

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*.hpp", src=os.path.join(self.source_folder, "src"),
             dst=os.path.join(self.package_folder, "include"))
        copy(self, "*.h", src=os.path.join(self.source_folder, "src"),
             dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "rs_driver")
        self.cpp_info.set_property("cmake_target_name", "rs_driver::rs_driver")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        if self.settings.os == "Windows":
            self.cpp_info.system_libs = ["ws2_32"]
        elif self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread"]
