from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomStreamDeckConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # hidapi is taken under its BSD-3-Clause licence (it offers GPL-3.0 and its
    # original one too) and goes into the module.
    default_options = {
        "hidapi/*:shared": False,
    }

    def requirements(self):
        self.requires("hidapi/0.15.0")

    def generate(self):
        CMakeDeps(self).generate()
