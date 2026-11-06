from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomEDSDKConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Canon's Linux library asks for libusb-1.0.so.0 by name. One version with the
    # plugins that load the same soname (PhantomRfidChip, PhantomFTDI, PhantomGPhoto2).
    default_options = {"libusb/*:shared": True}

    def requirements(self):
        if self.settings.os == "Linux":
            self.requires("libusb/1.0.30")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
