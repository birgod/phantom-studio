from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomFastDDSConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("fast-dds/3.4.3")

    def configure(self):
        # Taken into the module: nothing to ship beside it, and no clash with
        # the Fast DDS a ROS installation brings into the same process (the
        # ROS plugin's bridge maps its fastdds-3.x.dll).
        self.options["fast-dds"].shared = False
        self.options["fast-cdr"].shared = False
        # DDS Security would bring OpenSSL; plain participants are what the
        # nodes offer.
        self.options["fast-dds"].with_ssl = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
