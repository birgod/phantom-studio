from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhPythonPluginConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_python": [True, False]
    }
    default_options = {
        "use_system_python": True
    }

    def requirements(self):
        self.requires("pybind11/2.13.6")

        if not self.options.use_system_python:
            self.requires("cpython/3.12.7")

    def configure(self):
        self.settings.compiler.cppstd = "20"

        if not self.options.use_system_python:
            self.options["cpython"].shared = True

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)

        if not self.options.use_system_python:
            self.copy("*", src="lib/python*", dst="lib", keep_path=True)
            self.copy("python*", src="bin", dst="bin", keep_path=False)
