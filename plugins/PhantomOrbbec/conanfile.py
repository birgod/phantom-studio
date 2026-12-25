from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomOrbbecConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/orbbecsdk): Orbbec's prebuilt
        # release, which is not on conan-center.
        # 2.10.8 has none for macOS, which stays at the last that does.
        if self.settings.os == "Macos":
            self.requires("orbbecsdk/2.10.6")
        else:
            self.requires("orbbecsdk/2.10.8")

    def generate(self):
        CMakeDeps(self).generate()
