from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomONNXRuntimeConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so (shared=False) so it is
    # self-contained. Flip with_cuda here (and supportsDevice in the backend)
    # to add the CUDA execution provider on machines with a CUDA toolkit.
    default_options = {
        "onnxruntime/*:shared": False,
        "onnxruntime/*:fPIC": True,
        "onnxruntime/*:with_xnnpack": False,
        "onnxruntime/*:with_cuda": False,
    }

    def requirements(self):
        self.requires("onnxruntime/1.24.4")

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
