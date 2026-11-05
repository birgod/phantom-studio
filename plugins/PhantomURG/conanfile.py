from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomURGConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # urg_library is the plugin's own recipe (conan/recipes/urg_library): it is
    # not on conan-center.
    def requirements(self):
        self.requires("urg_library/1.2.10")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
