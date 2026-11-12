from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomZeroMQConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("zeromq/4.3.5")

    def configure(self):
        zmq = self.options["zeromq"]
        # Taken into the module: nothing to ship beside it.
        zmq.shared = False
        # CURVE security would bring libsodium; plain sockets are what the
        # nodes offer.
        zmq.encryption = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
