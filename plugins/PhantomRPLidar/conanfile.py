from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRPLidarConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # rplidar_sdk is the plugin's own recipe (conan/recipes/rplidar_sdk): it is
    # not on conan-center, and it is taken at a commit newer than its last
    # release.
    def requirements(self):
        self.requires("rplidar_sdk/cci.20240408")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
