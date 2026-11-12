import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rm, rmdir
from conan.tools.microsoft import is_msvc
from conan.tools.scm import Version

required_conan_version = ">=2"


# conan-center-index's recipe (recipes/box2d/all), which stops at 3.1.1, with
# the 2.x branches dropped and 3.2's build options named.
class Box2dConan(ConanFile):
    name = "box2d"
    description = "Box2D is a 2D physics engine for games"
    license = "MIT"
    url = "https://github.com/conan-io/conan-center-index"
    homepage = "https://box2d.org/"
    topics = ("physics-engine", "graphic", "2d", "collision")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
        # SIMD contact solvers (SSE2 / NEON, AVX2 chosen at run time).
        "simd": [True, False],
        "double_precision": [True, False],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
        "simd": True,
        "double_precision": False,
    }

    @property
    def _compilers_minimum_version(self):
        return {
            "apple-clang": "10",
            "clang": "7",
            "gcc": "8",
            "msvc": "193",
        }

    def config_options(self):
        if self.settings.os == "Windows":
            self.options.rm_safe("fPIC")

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")
        # A C library.
        self.settings.rm_safe("compiler.cppstd")
        self.settings.rm_safe("compiler.libcxx")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def validate(self):
        minimum = self._compilers_minimum_version.get(str(self.settings.compiler))
        if minimum and Version(self.settings.compiler.version) < minimum:
            raise ConanInvalidConfiguration(
                f"{self.ref} requires C17, which your compiler does not support."
            )

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["CMAKE_POLICY_DEFAULT_CMP0077"] = "NEW"
        tc.cache_variables["CMAKE_COMPILE_WARNING_AS_ERROR"] = False
        tc.cache_variables["BOX2D_SAMPLES"] = False
        tc.cache_variables["BOX2D_UNIT_TESTS"] = False
        tc.cache_variables["BOX2D_BENCHMARKS"] = False
        tc.cache_variables["BOX2D_DOCS"] = False
        # Heavy internal checks in debug builds only; not for a package.
        tc.cache_variables["BOX2D_VALIDATE"] = False
        tc.cache_variables["BOX2D_PROFILE"] = False
        tc.cache_variables["BOX2D_SANITIZE"] = False
        tc.cache_variables["BOX2D_DISABLE_SIMD"] = not self.options.simd
        tc.cache_variables["BOX2D_DOUBLE_PRECISION"] = bool(
            self.options.double_precision
        )
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(
            self,
            "LICENSE",
            dst=os.path.join(self.package_folder, "licenses"),
            src=self.source_folder,
        )
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        rm(self, "*.pdb", self.package_folder, recursive=True)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "box2d")
        self.cpp_info.set_property("cmake_target_name", "box2d::box2d")
        postfix = "d" if self.settings.build_type == "Debug" else ""
        self.cpp_info.libs = [f"box2d{postfix}"]
        # What the library's own exported target carries PUBLIC.
        if self.options.double_precision:
            self.cpp_info.defines.append("BOX2D_DOUBLE_PRECISION")
        if self.settings.os == "Windows" and self.options.shared:
            self.cpp_info.defines.append("BOX2D_DLL")
        if self.settings.os in ["Linux", "FreeBSD"]:
            self.cpp_info.system_libs.append("m")
