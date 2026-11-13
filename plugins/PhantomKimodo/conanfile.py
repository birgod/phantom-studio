from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomKimodoConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # The recipe is the plugin's own (conan/recipes/kimodo-cpp): kimodo.cpp has
    # no releases and is in no index. GGML is linked into the plugin; Vulkan
    # runs it on any GPU, the CPU being the fallback.
    default_options = {
        "kimodo-cpp/*:with_vulkan": True,
    }

    def requirements(self):
        self.requires("kimodo-cpp/cci.20261029")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
