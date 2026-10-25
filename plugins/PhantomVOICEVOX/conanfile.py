from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomVOICEVOXConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # All the plugin's own recipes (conan/recipes): the core's prebuilt C API,
    # and the dictionary and the CPU runtime the plugin ships with.
    def requirements(self):
        self.requires("voicevox_core/0.17.1")
        self.requires("voicevox_onnxruntime/1.17.3")
        self.requires("open_jtalk_dic/1.11")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
