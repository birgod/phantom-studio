from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomRFIDConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # ⚠️ libusb is LGPL-2.1: linked dynamically and shipped beside the module,
    # where a user can replace it. Other plugins load libusb-1.0.so.0 into the
    # same process (PhantomFTDI, PhantomGPhoto2, PhantomRealsense), and
    # whichever is mapped first serves them all, so all ask for one version.
    default_options = {"libusb/*:shared": True}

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
