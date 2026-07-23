from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRaspberryPiConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # No external packages: c-periphery is vendored as a submodule and compiled
    # into the plugin. Kept for consistency with the other plugins' tooling.

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
