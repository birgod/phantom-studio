from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomOpenImageIOConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("openimageio/3.1.16.0")
        # The engine's own libraries, at the engine's versions
        # (engine/conanfile.py).
        self.requires("openexr/3.5.5", override=True)
        self.requires("libpng/1.6.59", override=True)
        self.requires("libjpeg-turbo/3.2.2", override=True)
        self.requires("pugixml/1.16", override=True)
        self.requires("yaml-cpp/0.9.0", override=True)
        self.requires("zstd/1.6.0", override=True)

    def configure(self):
        o = self.options["openimageio"]
        o.shared = False
        o.with_libjpeg = "libjpeg-turbo"
        # What PhOpenImageIOCodec reads beside the formats OpenImageIO has code
        # of its own for (TIFF it always has).
        o.with_giflib = True
        o.with_libwebp = True
        o.with_openjpeg = True
        # LGPL (libheif, LibRaw), or a format nobody has asked for.
        o.with_libheif = False
        o.with_raw = False
        o.with_libjxl = False
        o.with_libultrahdr = False
        o.with_openjph = False
        o.with_ptex = False
        o.with_ffmpeg = False
        o.with_freetype = False

        self.options["libtiff"].jpeg = "libjpeg-turbo"
        self.options["libtiff"].lzma = False
        # OpenEXR's, as the engine builds it.
        self.options["openjph"].with_executables = False
        self.options["openjph"].with_tiff = False
        # OpenColorIO, which OpenImageIO cannot be built without, opens its
        # configuration archives with it: deflate is all they use.
        # (plugins/conan/recipes: conancenter's does not link without OpenSSL.)
        self.options["minizip-ng"].with_openssl = False
        self.options["minizip-ng"].with_lzma = False
        self.options["minizip-ng"].with_bzip2 = False

    def generate(self):
        CMakeDeps(self).generate()
