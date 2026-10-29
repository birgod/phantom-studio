from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRoboSenseConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # rs_driver is the plugin's own recipe (conan/recipes/rs_driver): it is not
    # on conan-center. libpcap is for replaying captures, and static so the
    # bundle carries nothing beside the module; on Windows it is built for
    # reading files only, which is all a replay needs.
    default_options = {
        "libpcap/*:shared": False,
    }

    def requirements(self):
        self.requires("rs_driver/1.5.20")
        self.requires("libpcap/1.10.6")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
