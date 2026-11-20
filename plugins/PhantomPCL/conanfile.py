import os
import sys

from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

sys.path.insert(0, os.path.join(os.path.dirname(os.path.realpath(__file__)),
                                "..", "conan"))
import phantom_shared  # noqa: E402


class PhantomPCLConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        phantom_shared.require_pcl(self)

    def configure(self):
        phantom_shared.configure_pcl(self)

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
