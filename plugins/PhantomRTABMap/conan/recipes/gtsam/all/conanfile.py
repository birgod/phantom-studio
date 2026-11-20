import os

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rm, rmdir

required_conan_version = ">=2.0"


# GTSAM's core library for RTAB-Map's graph optimisation (and the gravity it
# keeps poses to): no Boost, no TBB, no unstable library, wrappers, tests or
# examples, and no -march=native -- a build that runs on the machine it is
# copied to. Eigen is the consumer's (one Eigen in a module), not the copy
# GTSAM carries; its own METIS, CCOLAMD and cephes are used.
# conan-center's recipe stops at 4.2.

class GtsamConan(ConanFile):
    name = "gtsam"
    description = "Georgia Tech Smoothing And Mapping: factor graphs for SLAM and SfM."
    license = "BSD-3-Clause"
    url = "https://github.com/borglab/gtsam"
    homepage = "https://gtsam.org"
    topics = ("slam", "factor graph", "optimization", "robotics")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"shared": [True, False], "fPIC": [True, False]}
    default_options = {"shared": False, "fPIC": True}

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        self.requires("eigen/[>=3.4 <6]", transitive_headers=True)

    def validate(self):
        check_min_cppstd(self, 17)

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["BUILD_SHARED_LIBS"] = bool(self.options.shared)
        off = ("GTSAM_USE_BOOST_FEATURES", "GTSAM_ENABLE_BOOST_SERIALIZATION",
               "GTSAM_WITH_TBB", "GTSAM_BUILD_UNSTABLE", "GTSAM_BUILD_TESTS",
               "GTSAM_BUILD_EXAMPLES_ALWAYS", "GTSAM_BUILD_TIMING_ALWAYS",
               "GTSAM_BUILD_PYTHON", "GTSAM_INSTALL_MATLAB_TOOLBOX",
               "GTSAM_UNSTABLE_BUILD_PYTHON", "GTSAM_BUILD_WITH_MARCH_NATIVE",
               "GTSAM_BUILD_TYPE_POSTFIXES", "GTSAM_WITH_EIGEN_MKL",
               "GTSAM_BUILD_WITH_PRECOMPILED_HEADERS", "GTSAM_BUILD_DOCS",
               # Warnings stay warnings: GCC 16 takes Eigen's fixed-size
               # matrices for uninitialised (maybe-uninitialized), and a
               # newer compiler should not stop a build of a released tag.
               "GTSAM_BUILD_WITH_WERROR")
        for name in off:
            tc.cache_variables[name] = False
        tc.cache_variables["GTSAM_USE_SYSTEM_EIGEN"] = True
        tc.cache_variables["GTSAM_USE_SYSTEM_METIS"] = False
        # ⚠️ GTSAM takes the machine's CCOLAMD, and turns CHOLMOD on, whenever
        # SuiteSparse is installed: the package would then need libraries
        # the machine it is copied to may not have. Its own CCOLAMD instead.
        tc.cache_variables["GTSAM_USE_SYSTEM_CCOLAMD"] = False
        # Nothing found on the machine.
        for package in ("Boost", "TBB", "MKL", "GooglePerfTools", "Doxygen",
                        "Python", "pybind11", "CHOLMOD", "CCOLAMD",
                        "SuiteSparse", "SuiteSparse_config"):
            tc.cache_variables[f"CMAKE_DISABLE_FIND_PACKAGE_{package}"] = True
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE*", self.source_folder,
             os.path.join(self.package_folder, "licenses"))
        CMake(self).install()
        for folder in ("cmake", os.path.join("lib", "cmake"), "share",
                       os.path.join("lib", "pkgconfig")):
            rmdir(self, os.path.join(self.package_folder, folder))
        # GTSAM's own test framework, installed whether tests are built or not.
        rm(self, "*CppUnitLite*", os.path.join(self.package_folder, "lib"))
        rmdir(self, os.path.join(self.package_folder, "include", "CppUnitLite"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "GTSAM")
        gtsam = self.cpp_info.components["gtsam"]
        gtsam.set_property("cmake_target_name", "gtsam")
        gtsam.libs = ["gtsam"]
        gtsam.requires = ["eigen::eigen", "metis", "cephes"]
        if self.settings.os in ("Linux", "FreeBSD"):
            gtsam.system_libs = ["pthread", "m"]
        # GTSAM's own METIS, installed beside it.
        metis = self.cpp_info.components["metis"]
        metis.set_property("cmake_target_name", "metis-gtsam")
        metis.libs = ["metis-gtsam"]
        # Its own special functions (the robust losses' shapes).
        cephes = self.cpp_info.components["cephes"]
        cephes.set_property("cmake_target_name", "cephes-gtsam")
        cephes.libs = ["cephes-gtsam"]
