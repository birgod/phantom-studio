from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomMariaDBConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("mariadb-connector-c/3.4.11")

    def configure(self):
        mariadb = self.options["mariadb-connector-c"]
        # LGPL: a shared library the plugin links and ships beside it, never
        # absorbed into the module.
        mariadb.shared = True
        # TLS: managed servers refuse anything else. OpenSSL goes into the
        # connector's own library.
        mariadb.with_ssl = "openssl"
        self.options["openssl"].shared = False
        # Only the remote_io plugin (LOAD DATA from a URL) would use it.
        mariadb.with_curl = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
