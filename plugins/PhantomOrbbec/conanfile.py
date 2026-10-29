from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOrbbecConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/orbbecsdk): Orbbec's prebuilt
        # release, which is not on conan-center.
        self.requires("orbbecsdk/2.10.6")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
