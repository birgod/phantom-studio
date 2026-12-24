from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomUSDConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The recipe is the plugin's own (conan/recipes/openusd): the scene
        # description as one library, without Hydra or Python.
        self.requires("openusd/26.11.1")

    def generate(self):
        CMakeDeps(self).generate()
