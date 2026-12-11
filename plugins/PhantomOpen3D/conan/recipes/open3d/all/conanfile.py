import os
import re

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, load, replace_in_file, rmdir, save

required_conan_version = ">=2.0"


# Open3D's C++ library, static, for PhantomOpen3D: no GUI, Python, sensors,
# CUDA, ISPC or IPP. Open3D's own releases carry their own Eigen and a GUI
# (filament, GL, X11) in a 200 MB library that exports Eigen 3.4 functions an
# Eigen 5 engine would swap in for its own. Here Eigen is the consumer's (one
# Eigen in a module); the rest is what Open3D's superbuild fetches and builds
# itself (assimp, BoringSSL, curl, Embree, OpenBLAS, TBB, VTK...), so the
# build needs the network and takes a long while.
#
# The visualization module still needs X11 and OpenGL headers to build, but
# linking with --as-needed leaves them out of a plugin that never draws. TBB
# is the one shared library, and goes beside the plugin.

class Open3DConan(ConanFile):
    name = "open3d"
    description = "Open3D: point clouds, meshes, registration and reconstruction."
    license = "MIT"
    url = "https://github.com/isl-org/Open3D"
    homepage = "https://www.open3d.org"
    topics = ("point-cloud", "registration", "surface-reconstruction", "3d")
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

    def validate(self):
        check_min_cppstd(self, "17")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        here = self.source_folder
        deps = os.path.join(here, "3rdparty", "find_dependencies.cmake")

        # OpenBLAS with LAPACK translated to C: no gfortran to build it and
        # no libgfortran to run it.
        text = load(self, deps)
        start = text.index("            # Install gfortran first for compiling OpenBLAS/Lapack from source.")
        keep = text.index("            include(${Open3D_3RDPARTY_DIR}/openblas/openblas.cmake)", start)
        text = text[:start] + text[keep:]
        start = text.index("            # Get gfortran library search directories.")
        keep = text.index("            list(APPEND Open3D_3RDPARTY_PRIVATE_TARGETS_FROM_CUSTOM Open3D::3rdparty_blas)", start)
        text = text[:start] + text[keep:]
        # curl without the machine's libidn2: nothing here resolves names.
        text = text.replace("find_library(LIBIDN2 NAMES idn2 libidn2 libidn2.so.0  )",
                            "set(LIBIDN2 OFF)")
        save(self, deps, text)

        openblas = os.path.join(here, "3rdparty", "openblas", "openblas.cmake")
        replace_in_file(self, openblas, "        -DTARGET=${OPENBLAS_TARGET}\n",
                        "        -DTARGET=${OPENBLAS_TARGET}\n"
                        "        -DNOFORTRAN=ON\n        -DC_LAPACK=ON\n        -DBUILD_TESTING=OFF\n")
        # Its byproduct was named after whatever lib_name another file left set.
        replace_in_file(self, openblas,
                        "${CMAKE_STATIC_LIBRARY_PREFIX}${lib_name}${lib_suffix}${CMAKE_STATIC_LIBRARY_SUFFIX}",
                        "${CMAKE_STATIC_LIBRARY_PREFIX}openblas${CMAKE_STATIC_LIBRARY_SUFFIX}")

        replace_in_file(self, os.path.join(here, "3rdparty", "curl", "curl.cmake"),
                        "set(curl_cmake_extra_args -DUSE_NGHTTP2=OFF)",
                        "set(curl_cmake_extra_args -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF)")

        # Assimp's USD importer brings tinyusdz, which GCC 16 does not compile
        # (it leaves out <cstdint>). Nothing here reads USD.
        replace_in_file(self, os.path.join(here, "3rdparty", "assimp", "assimp.cmake"),
                        "-DASSIMP_BUILD_USD_IMPORTER=ON", "-DASSIMP_BUILD_USD_IMPORTER=OFF")

        # Warnings stay warnings: a newer compiler finds new ones (GCC 16 reads
        # Eigen's fixed-size QR as out of bounds).
        warnings = os.path.join(here, "cmake", "Open3DShowAndAbortOnWarning.cmake")
        text = load(self, warnings)
        save(self, warnings, text.replace("-Wall -Wextra -Werror ", "-Wall -Wextra ")
                                 .replace("/W4 /WX ", "/W4 "))

        # The export would hold its consumers to a CMake policy's OLD behavior,
        # which CMake warns about and is to drop.
        replace_in_file(self, os.path.join(here, "cpp", "open3d", "Open3DConfig.cmake.in"),
                        "if(POLICY CMP0072)\n"
                        "    cmake_policy(SET CMP0072 @CMP0072_VALUE@)\n"
                        "endif()\n", "")

        # Its config where it is on every system (Windows puts it in CMake/):
        # package() and package_info() name it there.
        replace_in_file(self, os.path.join(here, "CMakeLists.txt"),
                        "set(Open3D_INSTALL_CMAKE_DIR CMake)",
                        "set(Open3D_INSTALL_CMAKE_DIR lib/cmake/${PROJECT_NAME})")

        # The library only: no command line tools, no apps.
        replace_in_file(self, os.path.join(here, "cpp", "CMakeLists.txt"),
                        "    add_subdirectory(tools)\n    add_subdirectory(apps)\n", "")

    def generate(self):
        tc = CMakeToolchain(self)
        for name, value in {
            "BUILD_SHARED_LIBS": False,
            "BUILD_GUI": False,
            "BUILD_PYTHON_MODULE": False,
            "BUILD_EXAMPLES": False,
            "BUILD_UNIT_TESTS": False,
            "BUILD_BENCHMARKS": False,
            "BUILD_WEBRTC": False,
            "BUILD_CUDA_MODULE": False,
            "BUILD_ISPC_MODULE": False,
            "BUILD_SYCL_MODULE": False,
            "BUILD_LIBREALSENSE": False,
            "BUILD_AZURE_KINECT": False,
            "BUILD_TENSORFLOW_OPS": False,
            "BUILD_PYTORCH_OPS": False,
            "WITH_IPP": False,
            "WITH_STUBGEN": False,
            "DEVELOPER_BUILD": False,
            # OpenBLAS rather than MKL on x86 too.
            "USE_BLAS": True,
            "USE_SYSTEM_EIGEN3": True,
            "CMAKE_POSITION_INDEPENDENT_CODE": bool(self.options.get_safe("fPIC", True)),
            # Some of what the superbuild fetches asks for a CMake older than
            # 3.5, which CMake 4 no longer pretends to be.
            "CMAKE_POLICY_VERSION_MINIMUM": "3.5",
            # The DLL runtime its consumers use (/MD); a static build defaults
            # to /MT, which they cannot link.
            "STATIC_WINDOWS_RUNTIME": False,
        }.items():
            tc.cache_variables[name] = value
        if self.settings.compiler != "msvc":
            # As the engine builds: no multiply and add fused into one
            # rounding. PoissonRecon's surface extraction meets the same value
            # computed fused in one cell and not in the next, and stops on a
            # loop that does not close (arm64, where GCC fuses).
            flags = ["-ffp-contract=off"]
            if (self.settings.compiler == "gcc" and self.settings.arch == "armv8"
                    and int(str(self.settings.compiler.version).split(".")[0]) >= 14):
                # GCC 14's arm64 load/store pair fusion drops stores.
                flags += ["-mno-early-ldp-fusion", "-mno-late-ldp-fusion"]
            tc.extra_cflags += flags
            tc.extra_cxxflags += flags
        # Its GLEW includes GLU, which nothing calls and a machine may not
        # have the headers of.
        tc.preprocessor_definitions["GLEW_NO_GLU"] = "1"
        if self.settings.compiler == "msvc":
            # OpenBLAS's lapack.h makes its complex types C99's _Complex, which
            # MSVC's C++ does not parse, unless it reads lapacke_config.h, whose
            # MSVC branch makes them std::complex.
            tc.preprocessor_definitions["HAVE_LAPACK_CONFIG_H"] = "1"
            tc.preprocessor_definitions["LAPACK_COMPLEX_CPP"] = "1"
        tc.generate()
        deps = CMakeDeps(self)
        deps.set_property("eigen", "cmake_config_version_compat", "AnyNewerVersion")
        deps.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        # Ninja goes on past a failed source, so a port's errors come in one
        # build rather than one a build.
        ninja = self.conf.get("tools.cmake.cmaketoolchain:generator") == "Ninja"
        cmake.build(build_tool_args=["-k", "0"] if ninja else None)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        # The export names the C library's parts by where they were on the
        # machine that built it.
        targets = os.path.join(self.package_folder, "lib", "cmake", "Open3D",
                               "Open3DTargets.cmake")
        text = load(self, targets)
        text = re.sub(r"/usr/lib(?:64)?(?:/[a-z0-9_]+-linux-gnu)?/lib(m|rt|dl|pthread)\.(?:so|a)",
                      r"\1", text)
        save(self, targets, text)

    def package_info(self):
        # Open3D's own config: it finds Threads, X11, Eigen3 and OpenGL, and
        # its export defines Open3D::Open3D with the libraries in the order
        # they link.
        self.cpp_info.set_property("cmake_file_name", "Open3D")
        self.cpp_info.set_property("cmake_target_name", "Open3D::Open3DPackage")
        self.cpp_info.set_property(
            "cmake_build_modules",
            [os.path.join("lib", "cmake", "Open3D", "Open3DConfig.cmake")])
        self.cpp_info.libs = []
        self.cpp_info.includedirs = ["include", os.path.join("include", "open3d", "3rdparty")]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread", "dl", "rt", "m"]
