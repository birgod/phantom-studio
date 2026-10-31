import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rm, rmdir

required_conan_version = ">=2.1"


# conan-center stops at 3.6. 4.x moves the cryptography into TF-PSA-Crypto
# (shipped inside the release tarball): the PSA API is the only one, the
# library is tfpsacrypto (formerly mbedcrypto), and every random number comes
# from PSA's process-wide generator -- hence threading on, see
# ph_tf_psa_crypto_config.h.
class MbedTlsConan(ConanFile):
    name = "mbedtls"
    description = "TLS, X.509 and PSA cryptography"
    topics = ("tls", "ssl", "x509", "psa", "crypto")
    homepage = "https://www.trustedfirmware.org/projects/mbed-tls/"
    license = "Apache-2.0 OR GPL-2.0-or-later"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    package_type = "static-library"
    languages = "C"
    exports_sources = "ph_tf_psa_crypto_config.h", "threading_alt.h"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["ENABLE_PROGRAMS"] = False
        tc.cache_variables["ENABLE_TESTING"] = False
        tc.cache_variables["MBEDTLS_FATAL_WARNINGS"] = False
        tc.cache_variables["USE_STATIC_MBEDTLS_LIBRARY"] = True
        tc.cache_variables["USE_SHARED_MBEDTLS_LIBRARY"] = False
        # The library's own build reads the file by its path here; consumers by
        # name, from the package (package_info).
        exports = self.export_sources_folder.replace("\\", "/")
        tc.cache_variables["TF_PSA_CRYPTO_USER_CONFIG_FILE"] = f"{exports}/ph_tf_psa_crypto_config.h"
        if self.settings.os == "Windows":
            # threading.h includes "threading_alt.h" from the include path.
            flag = "/I" if self.settings.compiler == "msvc" else "-I"
            tc.extra_cflags.append(f"{flag}{exports}")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        for header in self.exports_sources:
            copy(self, header, src=self.export_sources_folder, dst=os.path.join(self.package_folder, "include"))
        cmake = CMake(self)
        cmake.install()
        # The same library again under its 3.x name, for links that name it.
        rm(self, "*mbedcrypto.*", os.path.join(self.package_folder, "lib"))
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        rmdir(self, os.path.join(self.package_folder, "share"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "MbedTLS")
        self.cpp_info.set_property("cmake_target_name", "MbedTLS::mbedtls_all")

        crypto = self.cpp_info.components["tfpsacrypto"]
        crypto.set_property("cmake_target_name", "MbedTLS::tfpsacrypto")
        crypto.libs = ["tfpsacrypto"]
        crypto.defines = ['TF_PSA_CRYPTO_USER_CONFIG_FILE="ph_tf_psa_crypto_config.h"']
        if self.settings.os == "Windows":
            crypto.system_libs = ["bcrypt"]
        elif self.settings.os in ("Linux", "FreeBSD"):
            crypto.system_libs = ["pthread"]

        x509 = self.cpp_info.components["mbedx509"]
        x509.set_property("cmake_target_name", "MbedTLS::mbedx509")
        x509.libs = ["mbedx509"]
        x509.requires = ["tfpsacrypto"]

        tls = self.cpp_info.components["mbedtls"]
        tls.set_property("cmake_target_name", "MbedTLS::mbedtls")
        tls.libs = ["mbedtls"]
        tls.requires = ["mbedx509"]
        if self.settings.os == "Windows":
            tls.system_libs = ["ws2_32"]
