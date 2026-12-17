from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomTorchConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Which libtorch: "cpu", or a GPU line PyTorch publishes ("cu132", "cu134",
    # "cu135", "rocm10.1", "rocm10.2" for 2.16). The CMake cache variable
    # PH_TORCH_DEVICE passes it.
    default_options = {
        "libtorch/*:device": "cpu",
    }

    def requirements(self):
        # The plugin's own recipe (conan/recipes/libtorch): PyTorch's prebuilt
        # archives. conan-center's builds from source and does not with GCC 16.
        self.requires("libtorch/2.16.0")

    def generate(self):
        CMakeDeps(self).generate()
