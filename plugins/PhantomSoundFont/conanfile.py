from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomSoundFontConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # A single header (MIT). The recipe is the plugin's own
    # (conan/recipes/tinysoundfont): it is not on conan-center.
    def requirements(self):
        self.requires("tinysoundfont/cci.20261116")

    def generate(self):
        CMakeDeps(self).generate()
