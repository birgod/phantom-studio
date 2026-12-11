import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, replace_in_file, rmdir, save

required_conan_version = ">=2.0"


# RTAB-Map's core library (and utilite, which it is built on), for a program
# that drives it in-process: no GUI, apps, tools, examples or tests, and no
# camera SDK -- frames are handed to it. Graph optimisation is GTSAM, which
# keeps poses to the IMU's gravity (its own TORO is there too); the IMU filter
# its own Madgwick. Everything optional that RTAB-Map would
# look for on the machine is switched off by name.

class RtabmapConan(ConanFile):
    name = "rtabmap"
    description = "RTAB-Map: real-time appearance-based mapping (RGB-D, stereo and lidar graph SLAM)."
    license = "BSD-3-Clause"
    url = "https://github.com/introlab/rtabmap"
    homepage = "https://introlab.github.io/rtabmap"
    topics = ("slam", "mapping", "rgbd", "localization", "robotics")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"shared": [True, False], "fPIC": [True, False]}
    default_options = {"shared": False, "fPIC": True}

    # OpenCV 5's modules its headers include, and PCL's components it finds.
    _opencv_modules = ("core", "imgproc", "highgui", "stitching", "photo",
                       "video", "videoio", "calib", "geometry", "features")
    _pcl_components = ("io", "kdtree", "search", "surface", "filters",
                       "registration", "sample_consensus", "segmentation")

    # Everything RTAB-Map can take that this build does without.
    _off = ("QT", "TORCH", "PYTHON", "PDAL", "LIBLAS", "CUDASIFT", "FREENECT",
            "FREENECT2", "K4W2", "K4A", "OPENNI", "OPENNI2", "DC1394", "G2O",
            "CERES", "MRPT", "VERTIGO", "CVSBA", "POINTMATCHER",
            "CCCORELIB", "OPEN3D", "LOAM", "FLOAM", "LIOSAM", "FLYCAPTURE2",
            "ZED", "ZEDOC", "REALSENSE", "REALSENSE_SLAM", "REALSENSE2",
            "MYNTEYE", "DEPTHAI", "XVSDK", "ORBBEC_SDK", "OCTOMAP", "GRIDMAP",
            "CPUTSDF", "OPENCHISEL", "ALICE_VISION", "FOVIS", "VISO2", "DVO",
            "ORB_SLAM", "OKVIS", "MSCKF_VIO", "VINS_FUSION", "OPENVINS",
            "CUVSLAM", "FASTCV", "OPENMP", "OPENGV", "APRILTAG")

    exports_sources = "opencv5_comma.hpp"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        self.requires("opencv/5.1.0", transitive_headers=True)
        self.requires("pcl/1.15.1", transitive_headers=True)
        self.requires("eigen/[>=3.4 <6]", transitive_headers=True)
        self.requires("zlib/[>=1.2.11 <2]")
        self.requires("gtsam/4.3.0", transitive_headers=True)

    def validate(self):
        modules = set(str(self.dependencies["opencv"].options.modules).split(","))
        missing = [m for m in self._opencv_modules if m not in modules]
        if missing:
            raise ConanInvalidConfiguration(
                f"rtabmap needs opencv's modules {', '.join(missing)} "
                "(the consumer sets opencv/*:modules)")
        pcl = self.dependencies["pcl"].options
        off = [c for c in self._pcl_components if not getattr(pcl, c)]
        if off:
            raise ConanInvalidConfiguration(
                f"rtabmap needs pcl's components {', '.join(off)}")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        if os.path.abspath(self.export_sources_folder) != os.path.abspath(
                self.source_folder):
            copy(self, "opencv5_comma.hpp", self.export_sources_folder,
                 self.source_folder)
        # Conan's packages declare their components by target, not by the
        # module names RTAB-Map asks for; the whole package is what it links.
        cmakelists = os.path.join(self.source_folder, "CMakeLists.txt")
        replace_in_file(
            self, cmakelists,
            "FIND_PACKAGE(OpenCV REQUIRED QUIET COMPONENTS ${RTABMAP_OpenCV_COMPONENTS_5} "
            "OPTIONAL_COMPONENTS ${RTABMAP_OpenCV_OPTIONAL_COMPONENTS_5})",
            "FIND_PACKAGE(OpenCV REQUIRED CONFIG)")
        replace_in_file(
            self, cmakelists,
            "FIND_PACKAGE(PCL 1.7 REQUIRED QUIET COMPONENTS common io kdtree search "
            "surface filters registration sample_consensus segmentation )",
            "FIND_PACKAGE(PCL REQUIRED CONFIG)")
        # GTSAM 4.3's API (AttitudeFactor<Pose3>): its probe compiles against
        # the target before Conan's CMakeDeps has its usage requirements in
        # place and fails, and this GTSAM is the 4.3 release.
        save(self, os.path.join(self.source_folder, "cmake_modules",
                                "CheckGTSAMFeatures.cmake"),
             "ADD_DEFINITIONS(-DRTABMAP_GTSAM_HAS_ATTITUDE_FACTOR_TEMPLATE)\n")
        # GTSAM without Boost returns std::optional, which has no
        # is_initialized(); has_value() is in both.
        replace_in_file(
            self, os.path.join(self.source_folder, "corelib", "src",
                               "optimizer", "OptimizerGTSAM.cpp"),
            ".is_initialized()", ".has_value()")
        # Boost was for GTSAM before 4.3 (and libpointmatcher, not built);
        # this GTSAM is built without it and RTAB-Map's GTSAM code uses none.
        replace_in_file(self, cmakelists,
                        "IF(libpointmatcher_FOUND OR GTSAM_FOUND)",
                        "IF(libpointmatcher_FOUND)")
        # The C++ standard is the profile's (C++20). RTAB-Map picks its own
        # when it is not 17, and appends -std=c++14 or 11 after the
        # toolchain's -- below what PCL 1.15 builds with.
        replace_in_file(
            self, cmakelists,
            'IF((NOT (${CMAKE_CXX_STANDARD} STREQUAL "17")) AND (msckf_vio_FOUND',
            "IF(FALSE AND (msckf_vio_FOUND")
        replace_in_file(
            self, cmakelists,
            'IF(NOT ("${CMAKE_CXX_STANDARD}" STREQUAL "17") AND NOT '
            '("${CMAKE_CXX_STANDARD}" STREQUAL "14"))',
            "IF(FALSE)")

    def generate(self):
        tc = CMakeToolchain(self)
        # Forward slashes: the toolchain puts it in a CMake string, where a
        # Windows path's backslashes are escapes.
        comma = os.path.join(self.source_folder, "opencv5_comma.hpp").replace("\\", "/")
        tc.extra_cxxflags = [f"/FI{comma}" if self.settings.compiler == "msvc"
                             else f"-include {comma}"]
        tc.cache_variables["BUILD_SHARED_LIBS"] = bool(self.options.shared)
        for switch in ("BUILD_APP", "BUILD_TOOLS", "BUILD_EXAMPLES",
                       "BUILD_PERF_TESTS", "BUILD_DOCUMENTATION",
                       "BUILD_TESTING", "BUILD_AS_BUNDLE"):
            tc.cache_variables[switch] = False
        for feature in self._off:
            tc.cache_variables[f"WITH_{feature}"] = False
        for feature in ("TORO", "MADGWICK", "ORB_OCTREE", "GTSAM"):
            tc.cache_variables[f"WITH_{feature}"] = True
        # Its own copy of SQLite (the map's database) and no VTK, whatever
        # the machine has.
        tc.cache_variables["CMAKE_DISABLE_FIND_PACKAGE_SQLite3"] = True
        tc.cache_variables["CMAKE_DISABLE_FIND_PACKAGE_VTK"] = True
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", self.source_folder,
             os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        rmdir(self, os.path.join(self.package_folder, "bin"))

    def package_info(self):
        version = ".".join(str(self.version).split(".")[:2])
        include = os.path.join("include", f"rtabmap-{version}")
        self.cpp_info.set_property("cmake_file_name", "RTABMap")
        self.cpp_info.set_property("cmake_target_name", "rtabmap::rtabmap")

        utilite = self.cpp_info.components["utilite"]
        utilite.set_property("cmake_target_name", "rtabmap::utilite")
        utilite.libs = ["rtabmap_utilite"]
        utilite.includedirs = [include]
        if self.settings.os in ("Linux", "FreeBSD"):
            utilite.system_libs = ["pthread", "dl"]

        core = self.cpp_info.components["core"]
        core.set_property("cmake_target_name", "rtabmap::core")
        core.libs = ["rtabmap_core"]
        core.includedirs = [include]
        core.requires = ["utilite", "opencv::opencv", "pcl::pcl",
                         "eigen::eigen", "zlib::zlib", "gtsam::gtsam"]
