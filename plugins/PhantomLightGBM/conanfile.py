from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomLightGBMConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Statically linked into the plugin .so (shared=False) so it is
    # self-contained. with_openmp keeps the recipe default.
    default_options = {
        "lightgbm/*:shared": False,
        "lightgbm/*:fPIC": True,
    }

    def requirements(self):
        self.requires("lightgbm/4.6.0")
        # LightGBM 4.6.0 passes runtime format strings to fmt::format_to_n,
        # which fmt 12's consteval format-string check rejects under gcc/C++20.
        # Pin fmt to 10.2.1 (in the recipe's >=10.1.1 range; also what libtorch
        # uses, so no duplicate fmt build).
        self.requires("fmt/10.2.1", override=True)

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
