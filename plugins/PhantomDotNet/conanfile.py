from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomDotNetConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The runtime the plugin carries (conan/recipes/dotnet-runtime).
        self.requires("dotnet-runtime/10.0.16")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()
