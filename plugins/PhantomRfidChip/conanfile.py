from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomRfidChipConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The only dependency: raw USB. The chip protocols themselves are written
    # here, and the SPI / UART transports come from the engine's own pin
    # header devices (PhPinAccess) and PhSerialServer.
    def requirements(self):
        self.requires("libusb/1.0.29")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
