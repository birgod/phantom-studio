from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOpenMVGConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipes (conan/recipes): conan-center's OpenMVG
        # stops at 2.0 with Eigen 3.4, and its Ceres asks for 3.4 too.
        self.requires("openmvg/2.1")
        # The engine's Eigen: one Eigen in a module.
        self.requires("eigen/5.0.1", override=True)

    def generate(self):
        deps = CMakeDeps(self)
        deps.set_property("eigen", "cmake_config_version_compat", "AnyNewerVersion")
        deps.generate()
        CMakeToolchain(self).generate()
