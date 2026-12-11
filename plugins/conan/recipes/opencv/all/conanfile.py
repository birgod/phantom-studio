import os
import re
import textwrap

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.apple import is_apple_os
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.env import VirtualBuildEnv
from conan.tools.files import collect_libs, copy, get, replace_in_file, rmdir, save
from conan.tools.microsoft import is_msvc, msvc_runtime_flag
from conan.tools.scm import Version

required_conan_version = ">=2.1"


# OpenCV with its contrib modules, built from source (there is no prebuilt
# release but Windows'). In place of conan-center's recipe, which stops at 4.x
# and writes each module's dependencies by hand: 5.0 reorganised the modules
# (calib3d -> calib / geometry / stereo, features2d -> features, the Haar
# cascades into contrib's xobjdetect), and the table here is read from the
# sources instead (conandata.yml "modules", written by ../update.py).
#
# "modules" names what to build, comma-separated; what those require comes
# with them. Only a few third-party libraries are offered, all from Conan;
# everything OpenCV would find on the machine or download while configuring
# (IPP, KleidiCV, ONNX Runtime, fonts, LAPACK, GTK, FFmpeg ...) is switched
# off, so the build is the same everywhere.
class OpenCVConan(ConanFile):
    name = "opencv"
    license = "Apache-2.0"
    homepage = "https://opencv.org"
    description = "OpenCV (Open Source Computer Vision Library) with opencv_contrib"
    url = "https://github.com/opencv/opencv"
    topics = ("computer-vision", "deep-learning", "image-processing")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
        "modules": ["ANY"],
        # Eigen: posegraph optimisation in geometry; alphamat needs it.
        "with_eigen": [True, False],
        # dnn: ONNX / Caffe / TensorFlow models are protobuf.
        "with_protobuf": [True, False],
        # imgcodecs: the formats beside OpenCV's own (BMP, PNM, GIF, HDR, ...).
        "with_png": [True, False],
        "with_jpeg": [True, False],
        "with_tiff": [True, False],
        # Patented algorithms of xfeatures2d (SURF).
        "nonfree": [True, False],
        "cpu_baseline": [None, "ANY"],
        "cpu_dispatch": [None, "ANY"],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
        "modules": "core,imgproc,imgcodecs,videoio,highgui,calib,features,objdetect,"
                   "dnn,photo,video,stitching",
        "with_eigen": False,
        "with_protobuf": True,
        "with_png": True,
        "with_jpeg": True,
        "with_tiff": False,
        "nonfree": False,
        "cpu_baseline": None,
        "cpu_dispatch": None,
    }

    # Modules this recipe cannot build, and why. Everything else in the
    # version's table can be asked for.
    UNSUPPORTED = {
        "cuda": "CUDA is not offered",
        "cannops": "needs Huawei's CANN",
        "fastcv": "downloads Qualcomm's FastCV binaries while configuring",
        "viz": "needs VTK",
        "cnn_3dobj": "needs Caffe and VTK",
        "ovis": "needs Ogre",
        "cvv": "needs Qt",
        "hdf": "needs HDF5",
        "sfm": "needs Ceres, gflags and glog",
        "gapi": "needs ADE, which it would download while configuring",
    }

    # Third-party Conan components a module links, beside other modules.
    def _external(self, module):
        o = self.options
        return {
            "core": ["zlib::zlib"] + (["eigen::eigen"] if o.with_eigen else []),
            "dnn": ["protobuf::libprotobuf"] if o.with_protobuf else [],
            "imgcodecs": (["libpng::libpng"] if o.with_png else []) +
                         (["libjpeg-turbo::jpeg"] if o.with_jpeg else []) +
                         (["libtiff::libtiff"] if o.with_tiff else []),
            "freetype": ["freetype::freetype", "harfbuzz::harfbuzz"],
        }.get(module, [])

    def _system(self, module):
        os_ = self.settings.os
        libs, frameworks = [], []
        if module == "core":
            if os_ in ("Linux", "FreeBSD"):
                libs = ["dl", "m", "pthread", "rt"]
        elif module == "highgui":
            if os_ == "Windows":
                libs = ["comctl32", "gdi32", "ole32", "setupapi", "ws2_32"]
            elif os_ == "Macos":
                frameworks = ["Cocoa"]
        elif module == "imgcodecs" and is_apple_os(self):
            frameworks = ["CoreFoundation", "CoreGraphics", "AppKit"]
        elif module == "videoio" and is_apple_os(self):
            frameworks = ["Accelerate", "AVFoundation", "CoreGraphics", "CoreMedia",
                          "CoreVideo", "QuartzCore", "Cocoa"]
        return libs, frameworks

    @property
    def _table(self):
        return self.conan_data["modules"][self.version]

    @property
    def _asked(self):
        return [m.strip() for m in str(self.options.modules).split(",") if m.strip()]

    @property
    def _built(self):
        # The modules asked for and what they require, transitively. A module's
        # optional dependencies are used when they are built anyway.
        table = self._table
        built, pending = {"core"}, list(self._asked)
        while pending:
            module = pending.pop()
            if module in built or module not in table:
                continue
            built.add(module)
            pending.extend(table[module]["requires"])
        return built

    def _links(self, module):
        entry = self._table[module]
        return [m for m in entry["requires"] + entry.get("optional", [])
                if m in self._built and m != module]

    @property
    def _contrib(self):
        return any(self._table[m].get("contrib") for m in self._built)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC
        if is_msvc(self) and self.settings.arch == "armv8":
            # https://github.com/opencv/opencv/issues/25052
            self.options.cpu_baseline = "NEON"
            self.options.cpu_dispatch = ""

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")
        if "dnn" not in self._built:
            self.options.rm_safe("with_protobuf")
        if "imgcodecs" not in self._built:
            for option in ("with_png", "with_jpeg", "with_tiff"):
                self.options.rm_safe(option)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        self.requires("zlib/[>=1.2.11 <2]")
        if self.options.with_eigen:
            self.requires("eigen/3.4.0")
        if self.options.get_safe("with_protobuf"):
            # Its symbols are exposed through dnn's headers.
            self.requires("protobuf/[>=3.21.12 <8]", transitive_libs=True)
        if self.options.get_safe("with_png"):
            self.requires("libpng/[>=1.6 <2]")
        if self.options.get_safe("with_jpeg"):
            self.requires("libjpeg-turbo/[>=3.0.2 <4]")
        if self.options.get_safe("with_tiff"):
            self.requires("libtiff/[>=4.6.0 <5]")
        if "freetype" in self._built:
            self.requires("freetype/[>=2.13.2 <3]")
            self.requires("harfbuzz/[>=8.3.0]")

    def build_requirements(self):
        if self.options.get_safe("with_protobuf"):
            # dnn's .pb.cc are regenerated for the protobuf it links.
            self.tool_requires("protobuf/<host_version>")

    def validate(self):
        check_min_cppstd(self, 17)
        table = self._table
        for module in self._asked:
            if module.startswith("cuda") or module == "cudev":
                raise ConanInvalidConfiguration(f"opencv: {module}: {self.UNSUPPORTED['cuda']}")
            if module not in table:
                raise ConanInvalidConfiguration(
                    f"opencv {self.version} has no module '{module}' "
                    f"(it has: {', '.join(sorted(table))})")
        for module in sorted(self._built):
            if module in self.UNSUPPORTED:
                raise ConanInvalidConfiguration(
                    f"opencv: {module} cannot be built here: {self.UNSUPPORTED[module]}")
        if "alphamat" in self._built and not self.options.with_eigen:
            raise ConanInvalidConfiguration("opencv: alphamat needs with_eigen=True")
        if self.options.nonfree and "xfeatures2d" not in self._built:
            raise ConanInvalidConfiguration("opencv: nonfree only changes xfeatures2d")

    def source(self):
        sources = self.conan_data["sources"][self.version]
        get(self, **sources["opencv"], strip_root=True)
        get(self, **sources["contrib"], destination="contrib", strip_root=True)

    def _patch_sources(self):
        src = self.source_folder
        # Third-party libraries OpenCV would build from its own copy, or
        # download: gone, so nothing falls back to them.
        for directory in ("clapack", "fastcv", "ffmpeg", "harfbuzz", "ippicv", "libjasper",
                          "libjpeg-turbo", "libpng", "libspng", "libtiff", "libtim-vx",
                          "libwebp", "openjpeg", "orbbecsdk", "protobuf", "tbb", "zlib",
                          "zlib-ng"):
            rmdir(self, os.path.join(src, "3rdparty", directory))
        # The install would write the build's own paths into the libraries.
        layout = os.path.join(src, "cmake", "OpenCVInstallLayout.cmake")
        replace_in_file(self, layout,
                        'ocv_update(CMAKE_INSTALL_RPATH "${CMAKE_INSTALL_PREFIX}/'
                        '${OPENCV_LIB_INSTALL_PATH}")', "")
        replace_in_file(self, layout, "set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)", "")
        # Only the contrib modules asked for are left, so none is picked up
        # because it happened to find something on the machine.
        modules = os.path.join(src, "contrib", "modules")
        for module in os.listdir(modules):
            path = os.path.join(modules, module)
            if os.path.isdir(path) and module not in self._built:
                rmdir(self, path)
        if "freetype" in self._built:
            # It looks with pkg-config; the packages are Conan's.
            cmake = os.path.join(modules, "freetype", "CMakeLists.txt")
            replace_in_file(self, cmake, "ocv_check_modules(FREETYPE freetype2)",
                            "find_package(Freetype REQUIRED MODULE)")
            replace_in_file(self, cmake, "FREETYPE_", "Freetype_")
            replace_in_file(self, cmake, "ocv_check_modules(HARFBUZZ harfbuzz)",
                            "find_package(harfbuzz REQUIRED CONFIG)")
            replace_in_file(self, cmake, "HARFBUZZ_", "harfbuzz_")

    def generate(self):
        VirtualBuildEnv(self).generate()
        tc = CMakeToolchain(self)
        v = tc.variables
        # One layout on every platform.
        v["OPENCV_CONFIG_INSTALL_PATH"] = "cmake"
        v["OPENCV_BIN_INSTALL_PATH"] = "bin"
        v["OPENCV_LIB_INSTALL_PATH"] = "lib"
        v["OPENCV_3P_LIB_INSTALL_PATH"] = "lib"
        v["OPENCV_INCLUDE_INSTALL_PATH"] = "include"
        v["OPENCV_OTHER_INSTALL_PATH"] = "res"
        v["OPENCV_LICENSES_INSTALL_PATH"] = "licenses"
        v["OPENCV_SKIP_CMAKE_CXX_STANDARD"] = True
        v["OPENCV_MODULES_PUBLIC"] = "opencv"
        v["OPENCV_FORCE_3RDPARTY_BUILD"] = False
        v["OPENCV_PYTHON_SKIP_DETECTION"] = True
        v["ENABLE_PIC"] = self.options.get_safe("fPIC", True)
        v["ENABLE_CCACHE"] = False
        v["ENABLE_DELAYLOAD"] = False
        v["CV_TRACE"] = False
        if is_msvc(self):
            v["BUILD_WITH_STATIC_CRT"] = "MT" in msvc_runtime_flag(self)
        # By .value: an option is never None itself, and an unset one would
        # pass "None", which turns off the SIMD code OpenCV's own sources
        # still call (dnn's NEON kernels on arm64).
        if self.options.cpu_baseline.value is not None:
            v["CPU_BASELINE"] = self.options.cpu_baseline
        if self.options.cpu_dispatch.value is not None:
            v["CPU_DISPATCH"] = self.options.cpu_dispatch

        for flag in ("DOCS", "EXAMPLES", "TESTS", "PERF_TESTS", "PACKAGE", "JAVA", "OBJC",
                     "FAT_JAVA_LIB", "ANDROID_PROJECTS", "ANDROID_EXAMPLES", "CUDA_STUBS",
                     "KOTLIN_EXTENSIONS", "USE_SYMLINKS", "ZLIB", "TIFF", "OPENJPEG",
                     "JASPER", "JPEG", "PNG", "WEBP", "HARFBUZZ", "TBB", "IPP_IW", "ITT",
                     "CLAPACK", "PROTOBUF"):
            v[f"BUILD_{flag}"] = False

        o = self.options
        enabled = {
            "EIGEN": o.with_eigen,
            "PROTOBUF": o.get_safe("with_protobuf", False),
            # TFLite: header-only, OpenCV's own copy (3rdparty/flatbuffers).
            "FLATBUFFERS": "dnn" in self._built,
            "PNG": o.get_safe("with_png", False),
            "JPEG": o.get_safe("with_jpeg", False),
            "TIFF": o.get_safe("with_tiff", False),
            "IMGCODEC_GIF": True, "IMGCODEC_HDR": True, "IMGCODEC_PFM": True,
            "IMGCODEC_PXM": True, "IMGCODEC_SUNRASTER": True,
            # Capture through the operating system only.
            "V4L": self.settings.os == "Linux",
            "MSMF": self.settings.os == "Windows",
            "MSMF_DXVA": self.settings.os == "Windows",
            "DSHOW": is_msvc(self),
            "AVFOUNDATION": is_apple_os(self),
            "WIN32UI": self.settings.os == "Windows",
            "PTHREADS_PF": self.settings.os != "Windows",
        }
        for name in ("AVIF", "CAROTENE", "KLEIDICV", "NDSRVP", "HAL_RVV", "FASTCV",
                     "CPUFEATURES", "VTK", "CUDA", "CUFFT", "CUBLAS", "CUDNN", "CUDNNJIT",
                     "NVCUVID", "NVCUVENC", "FFMPEG", "GSTREAMER", "GTK", "GTK_2_X",
                     "FRAMEBUFFER", "FRAMEBUFFER_XVFB", "WAYLAND", "IPP", "ARMPL", "VULKAN",
                     "OPENVINO", "WEBNN", "JASPER", "OPENJPEG", "JPEGXL", "WEBP", "HARFBUZZ",
                     "OPENEXR", "OPENGL", "OPENNI", "OPENNI2", "SPNG", "GDCM", "PVAPI",
                     "ARAVIS", "QT", "TBB", "HPX", "OPENMP", "UEYE", "XIMEA", "XINE", "CLP",
                     "OPENCL", "OPENCL_SVM", "OPENCLAMDFFT", "OPENCLAMDBLAS", "DIRECTX",
                     "DIRECTML", "OPENCL_D3D11_NV", "LIBREALSENSE", "VA", "VA_INTEL", "MFX",
                     "GDAL", "GPHOTO2", "LAPACK", "ITT", "ONNXRUNTIME", "TIMVX", "OBSENSOR",
                     "CANN", "ZLIB_NG", "ITALICFONT", "UNIFONT", "TESSERACT", "1394",
                     "ANDROID_MEDIANDK", "ANDROID_NATIVE_CAMERA"):
            enabled.setdefault(name, False)
        for name, on in enabled.items():
            v[f"WITH_{name}"] = bool(on)
        if o.get_safe("with_protobuf"):
            v["PROTOBUF_UPDATE_FILES"] = True
        v["OPENCV_ENABLE_NONFREE"] = o.nonfree

        # Which modules: every module the version has is named, on or off.
        v["BUILD_opencv_apps"] = False
        v["BUILD_opencv_world"] = False
        for module in ("java", "java_bindings_generator", "js", "js_bindings_generator",
                       "objc", "objc_bindings_generator", "python3", "python_bindings_generator",
                       "python_tests", "ts", "julia", "matlab"):
            v[f"BUILD_opencv_{module}"] = False
        for module in self._table:
            v[f"BUILD_opencv_{module}"] = module in self._built
        if self._contrib:
            v["OPENCV_EXTRA_MODULES_PATH"] = os.path.join(self.source_folder, "contrib",
                                                          "modules").replace("\\", "/")
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        self._patch_sources()
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        CMake(self).install()
        rmdir(self, os.path.join(self.package_folder, "cmake"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        for script in ("setup_vars_opencv5.cmd",):
            path = os.path.join(self.package_folder, script)
            if os.path.isfile(path):
                os.remove(path)
        v = Version(self.version)
        save(self, os.path.join(self.package_folder, self._variables),
             textwrap.dedent(f"""\
                 if(NOT DEFINED OpenCV_LIBS)
                     set(OpenCV_LIBS opencv::opencv)
                 endif()
                 set(OpenCV_VERSION_MAJOR {v.major})
                 set(OpenCV_VERSION_MINOR {v.minor})
                 set(OpenCV_VERSION_PATCH {v.patch})
             """))

    @property
    def _variables(self):
        return os.path.join("lib", "cmake", "opencv-variables.cmake")

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "OpenCV")
        self.cpp_info.set_property("cmake_build_modules", [self._variables])
        windows = self.settings.os == "Windows"
        suffix = "".join(self.version.split(".")) if windows else ""
        debug = "d" if windows and self.settings.build_type == "Debug" else ""
        # A static core carries the third-party archives OpenCV built (its
        # dnn's MLAS, ...): everything in lib/ that is not a module.
        third_party = []
        if not self.options.shared:
            third_party = [lib for lib in collect_libs(self)
                           if not re.match(r"opencv_", lib)]
        for module in sorted(self._built):
            component = self.cpp_info.components[f"opencv_{module}"]
            component.set_property("cmake_target_name", f"opencv_{module}")
            component.libs = [f"opencv_{module}{suffix}{debug}"]
            if module == "core":
                component.libs += third_party
            component.requires = [f"opencv_{m}" for m in self._links(module)]
            component.requires += self._external(module)
            component.system_libs, component.frameworks = self._system(module)
            component.resdirs = ["res"]
