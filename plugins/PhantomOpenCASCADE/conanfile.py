from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomOpenCASCADEConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The recipe is the plugin's own (conan/recipes/opencascade): only the
        # toolkits that read STEP. LGPL, so shared and shipped beside the module.
        self.requires("opencascade/8.0.1")

    def generate(self):
        CMakeDeps(self).generate()
