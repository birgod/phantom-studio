from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRealsenseConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("librealsense/2.58.1")

    def configure(self):
        # The plugin only talks to librealsense2 through its C++ API; the
        # rs-* command line tools are not shipped and only lengthen the build.
        self.options["librealsense"].tools = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
