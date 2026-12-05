from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomPostgreSQLConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("libpq/17.11")

    def configure(self):
        libpq = self.options["libpq"]
        # Taken into the module with its OpenSSL: nothing to ship beside it.
        libpq.shared = False
        # TLS: managed servers refuse anything else.
        libpq.with_openssl = True
        self.options["openssl"].shared = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
