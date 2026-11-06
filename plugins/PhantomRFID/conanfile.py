from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRFIDConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # Raw USB for the chips driven directly. Their protocols are written
        # here, and the SPI / UART transports come from the engine's own pin
        # header devices (PhPinAccess) and PhSerialServer.
        self.requires("libusb/1.0.30")
        # The recipe is the plugin's own (conan/recipes/logicalaccess):
        # conan-center does not carry it. It brings Boost and OpenSSL with it;
        # the engine carries neither, and never will.
        self.requires("logicalaccess/3.8.1")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
