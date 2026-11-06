from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomAzureKinectConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/azure-kinect-sensor-sdk):
        # Microsoft's prebuilt SDK, which is not on conan-center.
        self.requires("azure-kinect-sensor-sdk/1.4.2")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
