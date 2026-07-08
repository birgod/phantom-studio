from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomTorchConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so (shared=False) so it is
    # self-contained. CPU only for now; a CUDA-enabled libtorch can be swapped
    # in later (and PhTorchBackend::supportsDevice updated).
    default_options = {
        "libtorch/*:shared": False,
        "libtorch/*:fPIC": True,
        "libtorch/*:with_gflags": False,
        "libtorch/*:with_kleidiai": True,
        "libtorch/*:with_mimalloc": False,
        "libtorch/*:with_nnpack": True,
        "libtorch/*:with_numa": True,
    }

    def requirements(self):
        self.requires("libtorch/2.9.1")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
