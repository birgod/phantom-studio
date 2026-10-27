from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomSyphonConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Compiled into the plugin's shared object rather than shipped as
    # Syphon.framework. Its classes carry the plugin's own prefix, so another
    # copy of Syphon loaded beside this one -- Syphon.framework in a host,
    # another plugin -- does not stand in for them. The syphon recipe is the
    # plugin's own (conan/recipes/syphon): its last release is from 2020 and it
    # is not on conan-center.
    default_options = {
        "syphon/*:shared": False,
        "syphon/*:fPIC": True,
        "syphon/*:class_prefix": "Ph",
    }

    def requirements(self):
        # Syphon shares IOSurfaces, so there is nothing to require elsewhere.
        if self.settings.os == "Macos":
            self.requires("syphon/cci.20260921")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
