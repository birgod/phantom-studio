import os

from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain
from conan.tools.files import save

class PhantomEditorConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    options = {
        "use_system_qt": [True, False]
    }
    default_options = {
        "use_system_qt": True
    }

    def requirements(self):
        if not self.options.use_system_qt:
            self.requires("qt/6.12.1")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()

        # Qt is found through its own CMake package, which CMakeDeps does not
        # write, and the toolchain is read before ph_conan_install runs: say
        # where the kit is (nothing for a system Qt).
        prefix = ""
        if not self.options.use_system_qt:
            prefix = self.dependencies["qt"].package_folder.replace("\\", "/")
        save(self, os.path.join(self.generators_folder, "conan_qt.cmake"),
             f'set(PH_CONAN_QT_PREFIX "{prefix}")\n')
