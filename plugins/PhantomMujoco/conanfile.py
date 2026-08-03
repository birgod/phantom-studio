from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomMujocoConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    default_options = {"mujoco/*:shared": True}

    def requirements(self):
        self.requires("mujoco/3.10.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
