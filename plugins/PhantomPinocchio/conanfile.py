from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomPinocchioConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The recipe is the plugin's own (conan/recipes/pinocchio): its headers
    # alone, with the engine's Eigen -- the kinematic model handed across holds
    # Eigen vectors, and two versions in one module are two definitions of the
    # same inline functions (see PhantomPCL).
    def requirements(self):
        self.requires("pinocchio/3.8.0")
        self.requires("eigen/5.0.1", override=True)

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
