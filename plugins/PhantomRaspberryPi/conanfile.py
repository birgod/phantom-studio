from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRaspberryPiConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # No external packages: c-periphery comes in through the linked
    # PhantomCPeriphery plugin. Kept for consistency with the other plugins.

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
