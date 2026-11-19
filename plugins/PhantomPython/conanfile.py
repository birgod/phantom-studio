from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhantomPythonConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_python": [True, False]
    }
    default_options = {
        "use_system_python": False
    }

    def configure(self):
        # The Python carried is python.org's Windows build (conan/recipes/
        # cpython); elsewhere the plugin builds against the system's for now.
        if self.settings.os != "Windows":
            self.options.use_system_python = True

    def requirements(self):
        self.requires("pybind11/3.1.0")

        if not self.options.use_system_python:
            self.requires("cpython/3.15.2")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
