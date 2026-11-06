from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomPcapConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Static, so the bundle carries nothing beside the module. On Windows this
    # build reads and writes files and nothing else (PCAP_TYPE=null): capturing
    # takes Npcap, which may not be redistributed, so it is the user's to
    # install and is opened at run time (src/PhPcapApi.hpp).
    default_options = {
        "libpcap/*:shared": False,
    }

    def requirements(self):
        self.requires("libpcap/1.10.6")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
