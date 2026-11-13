from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomONNXRuntimeConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Which ONNX Runtime: "cpu", or a GPU line the release publishes ("cuda12",
    # "cuda13" for 1.32). The CMake cache variable PH_ONNXRUNTIME_DEVICE passes it.
    default_options = {
        "onnxruntime/*:device": "cpu",
    }

    def requirements(self):
        # The plugin's own recipe (conan/recipes/onnxruntime): the release's
        # prebuilt archives, in place of conan-center's source build.
        self.requires("onnxruntime/1.32.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
