from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomASIOConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Only the SDK's headers, compiled against; nothing of it is linked or
    # shipped. The asiosdk recipe is the plugin's own (conan/recipes/asiosdk):
    # the SDK may not be redistributed, so conan-center cannot carry it, and
    # the recipe downloads it from Steinberg instead.
    def requirements(self):
        if self.settings.os == "Windows":
            self.requires("asiosdk/2.3.4")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
