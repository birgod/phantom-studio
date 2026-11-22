from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOpen3DConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/open3d): conan-center has
        # none, and Open3D's own builds carry their own Eigen and a GUI.
        self.requires("open3d/0.20.0")
        # The engine's Eigen: one Eigen in a module.
        self.requires("eigen/5.0.1", override=True)

    def generate(self):
        deps = CMakeDeps(self)
        deps.set_property("eigen", "cmake_config_version_compat", "AnyNewerVersion")
        deps.generate()
        CMakeToolchain(self).generate()
