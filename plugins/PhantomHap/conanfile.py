from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomHapConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so so the bundle is self-contained;
    # snappy is small and HAP is the only thing here that wants it.
    default_options = {
        "snappy/*:shared": False,
        "snappy/*:fPIC": True,
    }

    def requirements(self):
        self.requires("snappy/1.2.1")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
