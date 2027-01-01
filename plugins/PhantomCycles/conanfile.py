from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomCyclesConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("cycles/5.3.0")
        # What its libraries ask for in different versions.
        self.requires("boost/1.88.0", override=True)
        # The engine's own libraries, at the engine's versions
        # (engine/conanfile.py).
        self.requires("openexr/3.5.5", override=True)
        self.requires("libpng/1.6.59", override=True)
        self.requires("libjpeg-turbo/3.2.2", override=True)
        self.requires("pugixml/1.16", override=True)
        self.requires("yaml-cpp/0.9.0", override=True)
        self.requires("zstd/1.6.0", override=True)

    def configure(self):
        # Pictures reach it from memory: of OpenImageIO's formats only those
        # it cannot be built without.
        o = self.options["openimageio"]
        o.shared = False
        o.with_libjpeg = "libjpeg-turbo"
        for name in ("giflib", "libwebp", "openjpeg", "libheif", "raw", "libjxl",
                     "libultrahdr", "openjph", "ptex", "ffmpeg", "freetype"):
            setattr(o, f"with_{name}", False)
        self.options["libtiff"].jpeg = "libjpeg-turbo"
        self.options["libtiff"].lzma = False
        # OpenEXR's, as the engine builds it.
        self.options["openjph"].with_executables = False
        self.options["openjph"].with_tiff = False
        # (plugins/conan/recipes: conancenter's does not link without OpenSSL.)
        self.options["minizip-ng"].with_openssl = False
        self.options["minizip-ng"].with_lzma = False
        self.options["minizip-ng"].with_bzip2 = False
        # As USD's recipe has it, so that there is one TBB in a process.
        self.options["onetbb"].tbbmalloc = False
        self.options["onetbb"].tbbbind = False
        # OpenVDB's recipe asks for this one library of it, which needs two more;
        # the rest would take longer than all else here.
        boost = self.options["boost"]
        for name in (
            "chrono", "cobalt", "context", "contract", "coroutine", "fiber",
            "graph", "graph_parallel", "json", "locale", "log", "math", "mpi",
            "nowide", "process", "program_options", "python", "serialization",
            "stacktrace", "test", "thread", "timer", "type_erasure", "url",
            "wave",
        ):
            setattr(boost, "without_" + name, True)
        boost.zlib = False
        boost.bzip2 = False

    def generate(self):
        CMakeDeps(self).generate()
