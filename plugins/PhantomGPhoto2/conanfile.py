from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomGPhoto2Conan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # ⚠️ libgphoto2 and libusb are LGPL-2.1: shipped beside the module, so a user
    # can replace them. Other plugins load libusb-1.0.so.0 into the same process
    # (PhantomRfidChip, PhantomFtdi), and whichever is mapped first serves them
    # all, so all of them ask for one version.
    default_options = {"libusb/*:shared": True}

    def requirements(self):
        if self.settings.os != "Windows":
            # The plugin's own recipe (conan/recipes/libgphoto2).
            self.requires("libgphoto2/2.5.34")
            self.requires("libusb/1.0.30")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
