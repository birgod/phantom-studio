from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomRealsenseConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # ⚠️ librealsense brings libusb (LGPL-2.1): linked
    # dynamically and shipped beside the module, where a user can replace it,
    # as the other plugins that load libusb-1.0.so.0 into this process do.
    default_options = {"libusb/*:shared": True}

    def requirements(self):
        self.requires("librealsense/2.58.1")
        # librealsense pins 1.0.26; one version for every plugin that ships
        # libusb-1.0.so.0 (see PhantomFTDI).
        self.requires("libusb/1.0.30", override=True)

    def configure(self):
        # The plugin only talks to librealsense2 through its C++ API; the
        # rs-* command line tools are not shipped and only lengthen the build.
        self.options["librealsense"].tools = False

    def generate(self):
        CMakeDeps(self).generate()
