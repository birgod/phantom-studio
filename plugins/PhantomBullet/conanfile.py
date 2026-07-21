from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomBulletConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    default_options = {"bullet3/*:bullet3": False}

    def requirements(self):
        self.requires("bullet3/3.25")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
