from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomLogicalAccessConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The recipe is the plugin's own (conan/recipes/logicalaccess):
    # conan-center does not carry it. It brings Boost and OpenSSL with it; the
    # engine carries neither, and never will.
    def requirements(self):
        self.requires("logicalaccess/3.8.1")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
