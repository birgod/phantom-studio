from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomSpoutConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin. The recipe is the plugin's own
    # (conan/recipes/spout2): conan-center does not carry it.
    default_options = {
        "spout2/*:shared": False,
    }

    def requirements(self):
        self.requires("spout2/2.007.018")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
