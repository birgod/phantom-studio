from conan import ConanFile
from conan.tools.cmake import CMakeDeps

class PhantomPythonConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_python": [True, False]
    }
    default_options = {
        "use_system_python": False
    }

    def requirements(self):
        self.requires("pybind11/3.1.0")

        if not self.options.use_system_python:
            self.requires("cpython/3.15.3")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()
