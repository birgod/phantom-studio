from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomJoltConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("joltphysics/5.6.0")

    def generate(self):
        CMakeDeps(self).generate()
