import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Blender's path tracer as libraries to call, which upstream only builds into an
# application of its own. With it come the sources of its kernels: a GPU's are
# compiled where they run.
#
# Two of its build files are replaced (external_libs.cmake and
# dependency_targets.cmake beside this): one looks for Blender's prebuilt
# libraries, the other is the one file of the build under the GPL.
class CyclesConan(ConanFile):
    name = "cycles"
    description = "A physically based path tracer"
    topics = ("rendering", "path-tracing")
    homepage = "https://www.cycles-renderer.org"
    license = "Apache-2.0"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "static-library"
    exports_sources = "external_libs.cmake", "dependency_targets.cmake"

    # In the order they use one another.
    _libs = ["cycles_session", "cycles_scene", "cycles_integrator", "cycles_bvh",
             "cycles_subd", "cycles_device", "cycles_kernel_cpu", "cycles_graph",
             "cycles_util", "extern_sky"]

    def requirements(self):
        # In its headers.
        for of in ("openimageio/3.1.16.0", "opencolorio/2.5.2", "openvdb/12.1.1"):
            self.requires(of, transitive_headers=True, transitive_libs=True)
        # The one OpenUSD and Open3D carry: a process can only hold one.
        self.requires("onetbb/2021.12.0", transitive_headers=True, transitive_libs=True,
                      options={"tbbmalloc": False, "tbbbind": False})
        self.requires("openimagedenoise/2.5.1", transitive_headers=True, transitive_libs=True)
        self.requires("openexr/3.5.5")
        self.requires("zstd/1.6.0")
        self.requires("zlib/[>=1.2.11 <2]")
        if self.settings.arch == "armv8":
            self.requires("sse2neon/1.9.1", transitive_headers=True)

    def validate(self):
        check_min_cppstd(self, 17)
        if self.settings.os != "Macos":
            raise ConanInvalidConfiguration("only tried on macOS so far")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        sources = self.conan_data["sources"][self.version]
        get(self, **sources["cycles"], strip_root=True)
        get(self, **sources["openvdb"], strip_root=True, destination="openvdb",
            pattern="*/nanovdb/*")
        copy(self, "*.h", src=os.path.join(self.source_folder, "openvdb", "nanovdb", "nanovdb"),
             dst=os.path.join(self.source_folder, "third_party", "vdb", "nanovdb"))
        for name in ("external_libs.cmake", "dependency_targets.cmake"):
            copy(self, name, src=self.export_sources_folder,
                 dst=os.path.join(self.source_folder, "src", "cmake"))

    def generate(self):
        tc = CMakeToolchain(self)
        for part in ("ALEMBIC", "EMBREE", "LOGGING", "OPENSUBDIV", "PUGIXML", "OSL", "USD",
                     "HYDRA_RENDER_DELEGATE", "STANDALONE_GUI"):
            tc.cache_variables[f"WITH_CYCLES_{part}"] = False
        tc.cache_variables["WITH_LIBS_PRECOMPILED"] = False
        tc.cache_variables["WITH_CYCLES_DEVICE_METAL"] = self.settings.os == "Macos"
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        # Not its application.
        cmake.build(target=[lib for lib in self._libs if lib != "cycles_kernel_cpu"])

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*", src=os.path.join(self.source_folder, "src", "doc", "license"),
             dst=os.path.join(self.package_folder, "licenses"))
        for lib in self._libs:
            copy(self, f"*{lib}.a", src=self.build_folder,
                 dst=os.path.join(self.package_folder, "lib"), keep_path=False)
        src = os.path.join(self.source_folder, "src")
        include = os.path.join(self.package_folder, "include", "cycles")
        for part in ("bvh", "device", "graph", "integrator", "kernel", "scene", "session",
                     "subd", "util"):
            copy(self, "*.h", src=os.path.join(src, part), dst=os.path.join(include, part))
        for part in ("atomic", "sky/include", "vdb"):
            copy(self, "*.h", src=os.path.join(self.source_folder, "third_party", part),
                 dst=os.path.join(include, "third_party", part))
        # What the kernels are compiled from, where they run: path_init() is
        # given the folder that has this "source" in it.
        kernels = os.path.join(self.package_folder, "res", "source")
        for part in ("bake", "bvh", "camera", "closure", "device/gpu", "device/metal", "film",
                     "geom", "integrator", "light", "osl", "sample", "svm", "util"):
            for kind in ("*.h", "*.metal"):
                copy(self, kind, src=os.path.join(src, "kernel", part),
                     dst=os.path.join(kernels, "kernel", part))
        for name in os.listdir(os.path.join(src, "kernel")):
            if name.endswith(".h"):
                copy(self, name, src=os.path.join(src, "kernel"),
                     dst=os.path.join(kernels, "kernel"))
        copy(self, "*.h", src=os.path.join(src, "util"), dst=os.path.join(kernels, "util"))

    def package_info(self):
        info = self.cpp_info
        info.libs = [lib for lib in self._libs
                     if os.path.exists(os.path.join(self.package_folder, "lib", f"lib{lib}.a"))]
        info.includedirs = ["include/cycles", "include/cycles/third_party/atomic",
                            "include/cycles/third_party/sky/include",
                            "include/cycles/third_party/vdb"]
        info.resdirs = ["res"]
        # As it was built with: its classes are laid out by them.
        info.defines = ["CCL_NAMESPACE_BEGIN=namespace ccl {", "CCL_NAMESPACE_END=}",
                        "WITH_OCIO", "WITH_OPENVDB", "WITH_NANOVDB", "WITH_OPENIMAGEDENOISE"]
        if self.settings.arch == "armv8":
            info.defines.append("WITH_SSE2NEON")
        if self.settings.os == "Macos":
            info.defines.append("WITH_METAL")
            info.frameworks = ["Foundation", "Metal", "IOKit", "Carbon", "Accelerate"]
