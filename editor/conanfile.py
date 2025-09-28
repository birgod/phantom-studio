from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain

class PhantomEngineConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_qt": [True, False]
    }
    default_options = {
        "use_system_qt": True
    }

    def requirements(self):
        if not self.options.use_system_qt:
            self.requires("qt/6.8.3")

    def configure(self):
        self.settings.compiler.cppstd = "20"

        if not self.options.use_system_qt:
            self.options["qt"].shared = True
            self.options["qt"].qtshadertools = True
            self.options["qt"].qtdeclarative = True

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
