from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomDuckDBConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("duckdb/2.0.1")

    def configure(self):
        # Shared: the static library leaves its built-in extensions (Parquet,
        # JSON, ICU, the core functions) for the user to register one by one;
        # the shared one loads them itself.
        self.options["duckdb"].shared = True

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
