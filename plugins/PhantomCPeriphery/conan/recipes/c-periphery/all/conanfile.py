import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rmdir

required_conan_version = ">=2.1"


# Not on conan-center. Built with the project's own CMake, which probes the
# kernel headers for character-device GPIO support.
class CPeripheryConan(ConanFile):
    name = "c-periphery"
    description = "A C library for peripheral I/O (GPIO, LED, PWM, SPI, I2C, MMIO, Serial) in Linux"
    topics = ("gpio", "i2c", "spi", "pwm", "serial", "embedded")
    homepage = "https://github.com/vsergeev/c-periphery"
    license = "MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
    }
    package_type = "library"
    languages = "C"

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def validate(self):
        if self.settings.os != "Linux":
            raise ConanInvalidConfiguration(f"{self.ref} only supports Linux")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["BUILD_TESTS"] = False
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))

    def package_info(self):
        # The same names the project's own install exports.
        self.cpp_info.set_property("cmake_file_name", "periphery")
        self.cpp_info.set_property("cmake_target_name", "periphery::periphery")
        self.cpp_info.set_property("pkg_config_name", "libperiphery")
        self.cpp_info.libs = ["periphery"]
        # The headers are included bare ("gpio.h"), as its pkg-config file says.
        self.cpp_info.includedirs = [os.path.join("include", "periphery")]
