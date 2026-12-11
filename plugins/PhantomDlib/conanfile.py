from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomDlibConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("dlib/20.1")

    def configure(self):
        o = self.options["dlib"]
        o.shared = False
        o.fPIC = True
        # Pictures come in as the engine's images: no file formats, and no
        # database.
        o.with_gif = False
        o.with_jpeg = False
        o.with_png = False
        o.with_webp = False
        o.with_sqlite3 = False
        # The networks' convolutions are matrix products: without a BLAS dlib
        # multiplies them itself, several times slower. Not with MSVC: OpenBLAS
        # builds assembly, and CMake has no runtime library flags for MSVC's.
        o.with_openblas = self.settings.compiler != "msvc"
        # "auto" asks the CPU that builds it: a package that runs only where it
        # was built.
        if str(self.settings.arch) in ("x86", "x86_64"):
            o.with_sse2 = True
            o.with_sse4 = False
            o.with_avx = False

        b = self.options["openblas"]
        b.shared = False
        b.fPIC = True
        b.build_lapack = False
        # No thread pool: its threads would outlive the plugin's code when it
        # is unloaded, and the faces are run one at a time beside a scene.
        b.use_thread = False
        b.use_locking = True
        # Kernels for every CPU, chosen when it runs, not the builder's.
        b.dynamic_arch = True

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
