from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomVST3Conan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The interfaces alone (MIT), headers only; the rest of the SDK is not
    # needed to run plugins. The recipe is the plugin's own
    # (conan/recipes/vst3-pluginterfaces): it is not on conan-center.
    def requirements(self):
        self.requires("vst3-pluginterfaces/3.8.1")

    def generate(self):
        CMakeDeps(self).generate()
