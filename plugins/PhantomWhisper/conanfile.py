from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomWhisperConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin, CPU only for now. The recipe is the
    # plugin's own (conan/recipes/whisper-cpp): conan-center stops at 1.8.2.
    default_options = {
        "whisper-cpp/*:shared": False,
        "whisper-cpp/*:fPIC": True,
        "whisper-cpp/*:with_cuda": False,
        "whisper-cpp/*:with_vulkan": False,
    }

    def requirements(self):
        self.requires("whisper-cpp/1.9.5")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
