from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomPCLConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("pcl/1.14.1")
        # The engine's Eigen, not the 3.4 PCL's recipe asks for. Eigen is
        # header-only, so two versions in one module are two definitions of
        # the same inline functions, and the linker keeps one of each: a cloud
        # allocated by one version's aligned_malloc and freed by the other's
        # aligned_free corrupts the heap.
        self.requires("eigen/5.0.1", override=True)

    def configure(self):
        boost = self.options["boost"]
        boost.shared = False
        boost.fPIC = True
        boost.header_only = False
        boost.error_code_header_only = True
        boost.system_no_deprecated = True
        boost.filesystem_no_deprecated = True
        boost.pch = False
        boost.zlib = True
        boost.bzip2 = False
        boost.lzma = False
        boost.zstd = False
        boost.numa = False
        boost.with_stacktrace_backtrace = False

        keep_boost_components = {
            "atomic",
            "chrono",
            "container",
            "date_time",
            "exception",
            "filesystem",
            "iostreams",
            "random",
            "regex",
            "serialization",
            "system",
            "thread",
        }
        for component in (
            "atomic",
            "charconv",
            "chrono",
            "cobalt",
            "container",
            "context",
            "contract",
            "coroutine",
            "date_time",
            "exception",
            "fiber",
            "filesystem",
            "graph",
            "graph_parallel",
            "iostreams",
            "json",
            "locale",
            "log",
            "math",
            "mpi",
            "nowide",
            "process",
            "program_options",
            "python",
            "random",
            "regex",
            "serialization",
            "stacktrace",
            "system",
            "test",
            "thread",
            "timer",
            "type_erasure",
            "url",
            "wave",
        ):
            setattr(boost, f"without_{component}",
                    component not in keep_boost_components)

        o = self.options["pcl"]
        o.shared = False
        o.fPIC = True

        # PhantomPCL starts as an IO bridge. Keep heavy processing, UI, GPU, and
        # optional device dependencies out until a plugin feature actually needs
        # them.
        for component in (
            "2d",
            "features",
            "filters",
            "geometry",
            "kdtree",
            "keypoints",
            "ml",
            "outofcore",
            "people",
            "recognition",
            "registration",
            "sample_consensus",
            "search",
            "segmentation",
            "simulation",
            "stereo",
            "surface",
            "tracking",
            "visualization",
            "cuda_common",
            "cuda_features",
            "cuda_io",
            "cuda_sample_consensus",
            "cuda_segmentation",
            "gpu_containers",
            "gpu_features",
            "gpu_kinfu",
            "gpu_kinfu_large_scale",
            "gpu_octree",
            "gpu_people",
            "gpu_segmentation",
            "gpu_surface",
            "gpu_tracking",
            "gpu_utils",
            "apps",
            "tools",
        ):
            setattr(o, component, False)
        o.io = True
        o.octree = True

        o.with_cuda = False
        o.with_flann = False
        o.with_libusb = False
        o.with_opencv = False
        o.with_opengl = False
        o.with_openmp = False
        o.with_pcap = False
        o.with_png = False
        o.with_qhull = False
        o.with_qt = False
        o.with_vtk = False
        o.precompile_only_core_point_types = True
        o.add_build_type_postfix = False

        arch = str(self.settings.arch)
        o.use_sse = arch in ("x86", "x86_64")
        o.use_avx = arch == "x86_64"

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
