"""Conan settings several plugins share, kept in one place so they resolve to
one build of each library.

A plugin's conanfile imports this (conan runs a consumer conanfile from where
it is), and calls these from requirements() and configure().
"""


def require_pcl(conanfile):
    # plugins/conan/recipes/pcl: conan-center's stops at 1.14.1.
    conanfile.requires("pcl/1.15.1")
    # The engine's Eigen, not the 3.4 PCL's recipe asks for. Eigen is
    # header-only, so two versions in one module are two definitions of the
    # same inline functions, and the linker keeps one of each: a cloud
    # allocated by one version's aligned_malloc and freed by the other's
    # aligned_free corrupts the heap.
    conanfile.requires("eigen/5.0.1", override=True)


def configure_pcl(conanfile):
    """PCL and its Boost, the same for every plugin that links PCL
    (PhantomPCL, PhantomRTABMap): a different option is a different build."""
    boost = conanfile.options["boost"]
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

    o = conanfile.options["pcl"]
    o.shared = False
    o.fPIC = True

    # What PhantomPCL's nodes use -- segmentation (region growing,
    # supervoxels, min-cut), tracking (particle filter) and registration (ICP)
    # -- what RTAB-Map adds (io, surface), and what those are built on. UI,
    # GPU and device dependencies stay out.
    for component in (
        "keypoints",
        "outofcore",
        "people",
        "recognition",
        "simulation",
        "stereo",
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
    for component in (
        "2d",
        "features",
        "filters",
        "geometry",
        "io",
        "kdtree",
        "ml",
        "octree",
        "registration",
        "sample_consensus",
        "search",
        "segmentation",
        "surface",
        "tracking",
    ):
        setattr(o, component, True)

    o.with_cuda = False
    # kdtree and search are FLANN.
    o.with_flann = True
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

    # No AVX: under it PCL lays its Eigen members out on 32 bytes, the
    # engine on 16. Its classes are compiled in its libraries and set up
    # inline here, so the two sides read each other's members at different
    # offsets -- the particle filter read its particle count as garbage and
    # tried to allocate it.
    arch = str(conanfile.settings.arch)
    o.use_sse = arch in ("x86", "x86_64")
    o.use_avx = False


def require_opencv(conanfile):
    # plugins/conan/recipes/opencv: OpenCV 5 with its contrib modules, which
    # conan-center does not have.
    conanfile.requires("opencv/5.1.0")
    # Its image formats are the engine's own libraries, at the engine's
    # versions (engine/conanfile.py).
    conanfile.requires("libpng/1.6.59", override=True)
    conanfile.requires("libjpeg-turbo/3.2.1", override=True)


def configure_opencv(conanfile):
    """OpenCV, the same for every plugin that links it (PhantomOpenCV,
    PhantomRTABMap): the modules either uses, each linking only its own."""
    o = conanfile.options["opencv"]
    # PhantomOpenCV: camera calibration is calib (with geometry and stereo)
    # and objdetect's ChArUco; the camera rig matches SIFT (features); the
    # faces are YuNet and SFace, networks dnn runs (ONNX, so protobuf), and
    # the Haar cascade, contrib's xobjdetect since OpenCV 5 (which brings
    # imgcodecs; the engine reads pictures itself).
    # Optical flow (DIS, Farneback, Lucas-Kanade) and the MIL / ViT / Nano box
    # trackers are video; CSRT and KCF are contrib's tracking.
    # PhantomRTABMap: what RTAB-Map's headers include -- highgui, stitching,
    # photo and videoio, with no GUI or capture backend behind them -- and
    # JPEG and PNG, which it keeps a map's keyframes in (imencode).
    # The modules they require come along.
    o.modules = ("core,imgproc,calib,geometry,features,objdetect,dnn,"
                 "xobjdetect,video,tracking,highgui,stitching,photo,videoio")
    o.with_protobuf = True
    o.with_png = True
    o.with_jpeg = True
    o.with_tiff = False
