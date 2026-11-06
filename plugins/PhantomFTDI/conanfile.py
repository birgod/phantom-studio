from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomFTDIConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # ⚠️ libftdi is LGPL-2.1 and libusb is LGPL-2.1: both are linked
    # dynamically and shipped beside the module, so the user can replace either
    # with their own build. Absorbing them into the plugin the way
    # PhantomCPeriphery absorbs c-periphery (MIT) is not available here.
    default_options = {
        "libftdi/*:shared": True,
        "libusb/*:shared": True,
        # The C++ wrapper is what adds Boost and a second, GPL-2.0 licence
        # term to the package. Nothing here uses it -- the whole surface is
        # ftdi_*() from the C header.
        "libftdi/*:enable_cpp_wrapper": False,
    }

    def requirements(self):
        self.requires("libftdi/1.5")
        # libftdi pins libusb/1.0.26. PhantomRfidChip already ships 1.0.29, and
        # both plugins load into one process under the same soname
        # (libusb-1.0.so.0) -- whichever is mapped first serves both. Pinning
        # them to one version makes that harmless instead of arbitrary.
        self.requires("libusb/1.0.30", override=True)

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
