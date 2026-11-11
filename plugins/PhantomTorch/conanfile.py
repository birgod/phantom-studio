from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomTorchConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Which libtorch: "cpu", or a GPU line PyTorch publishes ("cu132", "cu134",
    # "rocm10.0" for 2.15). The CMake cache variable PH_TORCH_DEVICE passes it.
    default_options = {
        "libtorch/*:device": "cpu",
    }

    def requirements(self):
        # The plugin's own recipe (conan/recipes/libtorch): PyTorch's prebuilt
        # archives. conan-center's builds from source and does not with GCC 16.
        self.requires("libtorch/2.15.0")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
