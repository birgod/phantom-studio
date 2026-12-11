import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get

required_conan_version = ">=2.1"


# kimodo.cpp: NVIDIA Kimodo's text-to-motion diffusion model on GGML (CPU and
# Vulkan). Upstream has no releases and builds only from its git checkout with
# GGML as a submodule, so the recipe takes both archives at the pinned commits.
# Only the library is built and packaged, with GGML linked in statically: the
# consumer talks to it through the C API (kimodo_capi.h), which keeps its
# C++23 out of the consumer.
class KimodoCppConan(ConanFile):
    name = "kimodo-cpp"
    description = "NVIDIA Kimodo text-to-motion inference on GGML"
    topics = ("motion", "diffusion", "ggml", "text-to-motion")
    homepage = "https://github.com/localai-org/kimodo.cpp"
    # kimodo.cpp, and the GGML linked into it.
    license = "Apache-2.0 AND MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
        "with_vulkan": [True, False],
    }
    default_options = {
        "fPIC": True,
        "with_vulkan": True,
    }
    package_type = "static-library"

    def export_sources(self):
        export_conandata_patches(self)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def requirements(self):
        if self.options.with_vulkan:
            self.requires("vulkan-loader/[>=1.3]")
            # Header-only, for ggml-vulkan's build alone.
            self.requires("spirv-headers/[>=1.4]", visible=False)

    def build_requirements(self):
        if self.options.with_vulkan:
            self.tool_requires("shaderc/[>=2025.3]")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        data = self.conan_data["sources"][self.version]
        get(self, **data["kimodo"], strip_root=True)
        get(self, **data["ggml"], strip_root=True, destination=os.path.join(self.source_folder, "ggml"))
        apply_conandata_patches(self)

    def generate(self):
        CMakeDeps(self).generate()
        tc = CMakeToolchain(self)
        tc.cache_variables["BUILD_SHARED_LIBS"] = False
        tc.cache_variables["BUILD_TESTING"] = False
        tc.cache_variables["KIMODO_BUILD_TESTS"] = False
        tc.cache_variables["KIMODO_ENABLE_FUZZERS"] = False
        tc.cache_variables["KIMODO_ENABLE_VULKAN"] = bool(self.options.with_vulkan)
        # A package is built once and run elsewhere: not -march=native.
        tc.cache_variables["GGML_NATIVE"] = False
        tc.cache_variables["GGML_OPENMP"] = False
        # The CPU and Vulkan backends alone, as the C API offers: GGML would
        # otherwise build Metal and BLAS on Apple, which nothing links.
        tc.cache_variables["GGML_METAL"] = False
        tc.cache_variables["GGML_BLAS"] = False
        if self.options.with_vulkan:
            glslc = os.path.join(self.dependencies.build["shaderc"].cpp_info.bindir, "glslc")
            tc.cache_variables["Vulkan_GLSLC_EXECUTABLE"] = glslc.replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        # The library alone: the command-line tools and parity tests are not
        # packaged.
        cmake.build(target="kimodo")

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "NOTICE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "LICENSE", src=os.path.join(self.source_folder, "ggml"),
             dst=os.path.join(self.package_folder, "licenses", "ggml"))
        copy(self, "*.h", src=os.path.join(self.source_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))
        for pattern in ("*.lib", "*.a"):
            copy(self, pattern, src=self.build_folder, dst=os.path.join(self.package_folder, "lib"),
                 keep_path=False)

    def package_info(self):
        # Link order for single-pass linkers: kimodo, then GGML from the
        # frontend down to its base.
        self.cpp_info.libs = ["kimodo", "ggml"]
        if self.options.with_vulkan:
            self.cpp_info.libs.append("ggml-vulkan")
            self.cpp_info.requires.append("vulkan-loader::vulkan-loader")
        self.cpp_info.libs += ["ggml-cpu", "ggml-base"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs.extend(["dl", "m", "pthread"])
        elif self.settings.os == "Macos":
            # ggml-cpu's vDSP, GGML_ACCELERATE being on by default on Apple.
            self.cpp_info.frameworks.append("Accelerate")
