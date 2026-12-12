from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomMujocoConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    default_options = {"mujoco/*:shared": True}

    def requirements(self):
        self.requires("mujoco/4.1.0")

    def generate(self):
        CMakeDeps(self).generate()
