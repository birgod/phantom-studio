import os

from conan import ConanFile
from conan.tools.apple import is_apple_os
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# conan-center stops at 0.62, and its recipe asks for mbedtls below 4. The
# header supports Mbed TLS 2.x to 4.x by itself; this recipe is conan-center's
# reduced to what the engine builds it with: TLS through Mbed TLS (our 4.x),
# non-blocking getaddrinfo, and the system CAs on macOS.
class CppHttplibConan(ConanFile):
    name = "cpp-httplib"
    description = "A C++11 single-file header-only cross platform HTTP/HTTPS library."
    license = "MIT"
    homepage = "https://github.com/yhirose/cpp-httplib"
    topics = ("http", "https", "header-only")
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    def requirements(self):
        self.requires("mbedtls/[>=4 <5]")

    def package_id(self):
        self.info.clear()

    def layout(self):
        basic_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "httplib.h", src=self.source_folder, dst=os.path.join(self.package_folder, "include", "httplib"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "httplib")
        self.cpp_info.set_property("cmake_target_name", "httplib::httplib")
        self.cpp_info.includedirs.append(os.path.join("include", "httplib"))
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.defines = ["CPPHTTPLIB_MBEDTLS_SUPPORT", "CPPHTTPLIB_USE_NON_BLOCKING_GETADDRINFO"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread", "anl"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["crypt32", "cryptui", "ws2_32"]
        elif is_apple_os(self):
            self.cpp_info.frameworks = ["CoreFoundation", "CFNetwork"]
            if self.settings.os == "Macos":
                # The system CAs come from the keychain.
                self.cpp_info.frameworks.append("Security")
