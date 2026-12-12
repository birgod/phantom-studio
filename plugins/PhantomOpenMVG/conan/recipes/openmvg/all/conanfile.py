import os
import re
from pathlib import Path

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, load, replace_in_file, rmdir, save

required_conan_version = ">=2.0"


# OpenMVG's libraries, static, for PhantomOpenMVG's structure from motion.
# conan-center's recipe stops at 2.0 and pins Eigen 3.4. Eigen is the
# consumer's (one Eigen in a module) and Ceres is the plugin's recipe; the rest
# is what OpenMVG carries (FLANN, LEMON, Osi/Clp, its image codecs), so nothing
# is looked for on the machine. No programs, no OpenCV, no OpenMP, and none of
# the flags OptimizeForArchitecture picks for the machine that builds it.

class OpenMvgConan(ConanFile):
    name = "openmvg"
    description = "Open Multiple View Geometry: structure from motion from pictures."
    license = "MPL-2.0"
    url = "https://github.com/openMVG/openMVG"
    homepage = "https://github.com/openMVG/openMVG"
    topics = ("structure-from-motion", "sfm", "photogrammetry", "multi-view-geometry")
    package_type = "static-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"fPIC": [True, False]}
    default_options = {"fPIC": True}

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        self.requires("eigen/[>=3.4 <6]", transitive_headers=True)
        self.requires("ceres-solver/2.2.0", transitive_headers=True, transitive_libs=True)
        self.requires("cereal/1.3.2", transitive_headers=True)

    def validate(self):
        check_min_cppstd(self, "17")

    def source(self):
        data = self.conan_data["sources"][self.version]
        get(self, **data["openmvg"], strip_root=True)
        # A git submodule, not in GitHub's archive of the tag.
        get(self, **data["osi_clp"], strip_root=True,
            destination=os.path.join(self.source_folder, "src", "dependencies", "osi_clp"))
        cmake = os.path.join(self.source_folder, "src", "CMakeLists.txt")
        # -march=native by another name: a build for the machine it ran on.
        replace_in_file(self, cmake, "OptimizeForArchitecture()", "")
        # The standard is the profile's: OpenMVG pins C++11, and Eigen 5 needs 14.
        replace_in_file(self, cmake, "set(CMAKE_CXX_STANDARD 11)", "")
        # cereal is conan's, not the submodule this checks for.
        replace_in_file(self, cmake,
                        "if (NOT EXISTS ${PROJECT_SOURCE_DIR}/dependencies/cereal/include)",
                        "if (FALSE)")
        # CMakeDeps names Eigen's include folders this way, not the way
        # Eigen's own config does.
        replace_in_file(self, cmake, "set(EIGEN_INCLUDE_DIRS ${EIGEN3_INCLUDE_DIR})",
                        "set(EIGEN_INCLUDE_DIRS ${Eigen3_INCLUDE_DIRS})")
        # zlib's command line tool, with its main(), is in OpenMVG's zlib
        # library: linked into a program, it is the program.
        replace_in_file(self, os.path.join(self.source_folder, "src", "third_party",
                                           "zlib", "CMakeLists.txt"),
                        "minigzip.c", "")
        # The Osi/Clp it carries binds with std::bind2nd, which C++17 removed
        # and the argument typedefs it reads, which C++20 did: libc++ and
        # MSVC's library have neither (libstdc++ keeps both).
        coin = os.path.join(self.source_folder, "src", "dependencies", "osi_clp",
                            "CoinUtils", "src")
        replace_in_file(self, os.path.join(coin, "CoinPackedMatrix.cpp"),
                        "std::bind2nd(std::plus<int>(), minorDim_)",
                        "[this](int i) { return i + minorDim_; }")
        for function, operator in (("plus", "+"), ("minus", "-"),
                                   ("multiplies", "*"), ("divides", "/")):
            replace_in_file(self, os.path.join(coin, "CoinPackedVector.cpp"),
                            f"std::bind2nd(std::{function}<double>(), value)",
                            f"[value](double x) {{ return x {operator} value; }}")
        # The FLANN it carries shuffles with std::random_shuffle and derives
        # from std::binary_function, both gone since C++17 from libc++ and
        # MSVC's library. The shuffles become the loop libstdc++'s
        # random_shuffle runs, so the same seed shuffles the same.
        flann = os.path.join(self.source_folder, "src", "third_party", "flann", "src",
                             "cpp", "flann")
        replace_in_file(self, os.path.join(flann, "util", "heap.h"),
                        "struct CompareT : public std::binary_function<T,T,bool>",
                        "struct CompareT")
        replace_in_file(self, os.path.join(flann, "util", "random.h"),
                        "std::random_shuffle(vals_.begin(), vals_.end(), generator);",
                        "for (int i = 1; i < size_; ++i) "
                        "std::swap(vals_[i], vals_[generator(i + 1)]);")
        for header, values in ((os.path.join("algorithms", "kdtree_index.h"), "ind"),
                               (os.path.join("util", "lsh_table.h"), "indices")):
            path = os.path.join(flann, header)
            replace_in_file(self, path, "#include <algorithm>",
                            "#include <algorithm>\n#include <cstdlib>")
            replace_in_file(self, path,
                            f"std::random_shuffle({values}.begin(), {values}.end());",
                            f"for (size_t i = 1; i < {values}.size(); ++i) "
                            f"std::swap({values}[i], {values}[std::rand() % (i + 1)]);")
        # Without __GNUC__ its Hamming distance counts bits with a table, and
        # passes a byte count times a type the branch never declares.
        replace_in_file(self, os.path.join(flann, "algorithms", "dist.h"),
                        "reinterpret_cast<const unsigned char*> (b), size * sizeof(pop_t));",
                        "reinterpret_cast<const unsigned char*> (b), static_cast<int>(size));")
        # Its libpng takes any Apple target for classic Mac OS and asks for
        # <fp.h>, which no SDK has had for decades.
        replace_in_file(self, os.path.join(self.source_folder, "src", "third_party", "png",
                                           "pngpriv.h"),
                        "defined(THINK_C) || defined(__SC__) || defined(TARGET_OS_MAC)",
                        "defined(THINK_C) || defined(__SC__)")
        # Ceres writes the angle-axis into const Eigen locals left
        # uninitialized, which MSVC refuses: they are written, so not const.
        rotation_l1 = os.path.join(self.source_folder, "src", "openMVG", "multiview",
                                   "rotation_averaging_l1.cpp")
        replace_in_file(self, rotation_l1, "const openMVG::Vec3 erij;", "openMVG::Vec3 erij;")
        replace_in_file(self, rotation_l1, "const Mat3 eRi;", "Mat3 eRi;")
        # Its headers use assert without <cassert>, which MSVC's library does
        # not bring in along the way; the plugin includes them too (its own
        # sources get /FIassert.h, see generate()).
        for header in Path(self.source_folder, "src", "openMVG").rglob("*.hpp"):
            text = load(self, header)
            if "assert(" in text and "<cassert>" not in text and "<assert.h>" not in text:
                save(self, header, text.replace("#include", "#include <cassert>\n#include", 1))
        # The image libraries OpenMVG carries, never the machine's.
        for package in ("JPEG", "PNG", "TIFF"):
            replace_in_file(self, cmake, f"find_package({package} QUIET)", "")

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["OpenMVG_BUILD_SHARED"] = False
        tc.cache_variables["OpenMVG_BUILD_TESTS"] = False
        tc.cache_variables["OpenMVG_BUILD_DOC"] = False
        tc.cache_variables["OpenMVG_BUILD_EXAMPLES"] = False
        tc.cache_variables["OpenMVG_BUILD_OPENGL_EXAMPLES"] = False
        tc.cache_variables["OpenMVG_BUILD_SOFTWARES"] = False
        tc.cache_variables["OpenMVG_BUILD_GUI_SOFTWARES"] = False
        tc.cache_variables["OpenMVG_BUILD_COVERAGE"] = False
        tc.cache_variables["OpenMVG_USE_OPENMP"] = False
        tc.cache_variables["OpenMVG_USE_OPENCV"] = False
        tc.cache_variables["OpenMVG_USE_OCVSIFT"] = False
        tc.cache_variables["OpenMVG_USE_LIGT"] = True
        is_x86 = str(self.settings.arch) in ("x86", "x86_64")
        tc.cache_variables["USE_SSE2"] = is_x86
        tc.cache_variables["USE_AVX"] = False
        tc.cache_variables["USE_AVX2"] = False
        tc.cache_variables["CMAKE_DISABLE_FIND_PACKAGE_OpenMP"] = True
        tc.cache_variables["CMAKE_DISABLE_FIND_PACKAGE_OpenCV"] = True
        # The Osi/Clp it carries asks for a CMake older than 3.5, which CMake 4
        # no longer pretends to be.
        tc.cache_variables["CMAKE_POLICY_VERSION_MINIMUM"] = "3.5"
        # Warnings stay warnings: GCC 16 finds plenty in code this old.
        tc.cache_variables["CMAKE_COMPILE_WARNING_AS_ERROR"] = False
        # Dozens of its sources use assert without <cassert> too. <assert.h>,
        # which C takes as well: the Visual Studio generator makes a C++ flag
        # the project's ForcedIncludeFiles, and its libtiff (C with one .cxx)
        # then has <cassert> forced into C sources.
        if self.settings.compiler == "msvc":
            tc.extra_cxxflags.append("/FIassert.h")
            # The VLFeat SIFT it carries checks __SSE2__, which MSVC never
            # defines: x64 always has SSE2.
            if str(self.settings.arch) == "x86_64":
                tc.extra_cflags.append("/D__SSE2__")
        tc.generate()
        deps = CMakeDeps(self)
        deps.set_property("eigen", "cmake_config_version_compat", "AnyNewerVersion")
        deps.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=os.path.join(self.source_folder, "src"))
        # Ninja goes on past a failed source, so a port's errors come in one
        # build rather than one a build.
        ninja = self.conf.get("tools.cmake.cmaketoolchain:generator") == "Ninja"
        cmake.build(build_tool_args=["-k", "0"] if ninja else None)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "LICENSE*", src=os.path.join(self.source_folder, "src", "dependencies", "osi_clp"),
             dst=os.path.join(self.package_folder, "licenses", "osi_clp"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        # The export names where things were on the machine that built it:
        # this package's own folder, the Eigen it was built with (the
        # consumer brings its own), and the C library's maths by full path.
        targets = os.path.join(self.package_folder, "lib", "openMVG", "cmake",
                               "OpenMVGTargets.cmake")
        replace_in_file(self, targets, self.package_folder.replace("\\", "/"),
                        "${_IMPORT_PREFIX}", strict=False)
        text = load(self, targets)
        text = re.sub(r';[^;"]*/eigen3(?=[;"])', "", text)
        # macOS: the SDK of that machine's Xcode, whose path a runner image or
        # another Mac does not have, and make then has no rule for the file.
        text = re.sub(r'[^;"]*/SDKs/MacOSX[0-9.]*\.sdk/usr/lib/lib([A-Za-z0-9_]+)\.tbd',
                      r"\1", text)
        save(self, targets, text)
        replace_in_file(self, targets, "/usr/lib/libm.so", "m", strict=False)
        replace_in_file(self, targets, "/usr/lib64/libm.so", "m", strict=False)

    def package_info(self):
        # OpenMVG's own export defines the libraries and the order they link
        # in (OpenMVG::openMVG_sfm ...); the config CMakeDeps writes includes
        # it. The consumer finds Ceres, cereal and Threads first: the export
        # names their targets.
        self.cpp_info.set_property("cmake_file_name", "OpenMVG")
        self.cpp_info.set_property("cmake_target_name", "OpenMVG::OpenMVG")
        self.cpp_info.set_property(
            "cmake_build_modules",
            [os.path.join("lib", "openMVG", "cmake", "OpenMVGTargets.cmake")])
        self.cpp_info.libs = []
        self.cpp_info.includedirs = ["include", os.path.join("include", "openMVG")]
