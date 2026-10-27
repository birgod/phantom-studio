from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomHapConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so so the bundle is self-contained;
    # snappy is small and HAP is the only thing here that wants it. The hap
    # recipe is the plugin's own (conan/recipes/hap): it has no releases and
    # is not on conan-center.
    default_options = {
        "hap/*:shared": False,
        "hap/*:fPIC": True,
        "snappy/*:shared": False,
        "snappy/*:fPIC": True,
    }

    def requirements(self):
        self.requires("hap/cci.20240725")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
