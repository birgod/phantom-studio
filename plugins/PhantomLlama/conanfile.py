from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomLlamaConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so, CPU only for now. GPU backends
    # (CUDA / Vulkan) can be enabled here later.
    default_options = {
        "llama-cpp/*:shared": False,
        "llama-cpp/*:fPIC": True,
        "llama-cpp/*:with_examples": False,
        "llama-cpp/*:with_cuda": False,
        "llama-cpp/*:with_curl": False,
        "llama-cpp/*:with_vulkan": False,
    }

    def requirements(self):
        self.requires("llama-cpp/b6565")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
