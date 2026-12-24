from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomOpenColorIOConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("opencolorio/2.6.0")
        # The engine's own libraries, at the engine's versions
        # (engine/conanfile.py).
        self.requires("openexr/3.5.5", override=True)
        self.requires("yaml-cpp/0.9.0", override=True)
        self.requires("zstd/1.6.0", override=True)

    def configure(self):
        self.options["opencolorio"].shared = False
        # OpenEXR's, as the engine builds it.
        self.options["openjph"].with_executables = False
        self.options["openjph"].with_tiff = False
        # Opens configuration archives (.ocioz): deflate is all they use.
        # (plugins/conan/recipes: conancenter's does not link without OpenSSL.)
        self.options["minizip-ng"].with_openssl = False
        self.options["minizip-ng"].with_lzma = False
        self.options["minizip-ng"].with_bzip2 = False

    def generate(self):
        CMakeDeps(self).generate()
