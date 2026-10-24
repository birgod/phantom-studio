import os
import textwrap

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.apple import is_apple_os
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rm, save
from conan.tools.scm import Version

required_conan_version = ">=2.1"


# conan-center-index's whisper-cpp (1.8.2), brought forward to 1.9.x: the
# project moved to ggml-org, the WHISPER_NO_* switches became ggml's own
# GGML_* options, and the release also builds and installs parakeet.
class WhisperCppConan(ConanFile):
    name = "whisper-cpp"
    description = "High-performance inference of OpenAI's Whisper automatic speech recognition (ASR) model"
    topics = ("whisper", "asr")
    url = "https://github.com/conan-io/conan-center-index"
    homepage = "https://github.com/ggml-org/whisper.cpp"
    license = "MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
        "sanitize_thread": [True, False],
        "sanitize_address": [True, False],
        "sanitize_undefined": [True, False],
        "no_avx": [True, False],
        "no_avx2": [True, False],
        "no_fma": [True, False],
        "no_f16c": [True, False],
        "no_accelerate": [True, False],
        "metal": [True, False],
        "with_coreml": [True, False],
        "coreml_allow_fallback": [True, False],
        "with_blas": [True, False],
        "with_openvino": [True, False],
        "with_cuda": [True, False],
        "with_vulkan": [True, False],
    }
    default_options = {
        "shared": False,
        "fPIC": True,
        "sanitize_thread": False,
        "sanitize_address": False,
        "sanitize_undefined": False,
        "no_avx": False,
        "no_avx2": False,
        "no_fma": False,
        "no_f16c": False,
        "no_accelerate": False,
        "metal": True,
        "with_coreml": False,
        "coreml_allow_fallback": False,
        "with_blas": False,
        "with_openvino": False,
        "with_cuda": False,
        "with_vulkan": False,
    }
    package_type = "library"

    @property
    def _min_cppstd(self):
        return "17"

    @property
    def _compilers_minimum_version(self):
        return {
            "gcc": "9",
            "clang": "7",
            "apple-clang": "11",
            "msvc": "192",
        }

    @property
    def _cuda_build_module(self):
        # Consumers of a static build with CUDA need the toolkit's libraries;
        # there is no CUDA recipe to require them from.
        return textwrap.dedent("""\
            find_dependency(CUDAToolkit REQUIRED)
            if (WIN32)
                target_link_libraries(whisper-cpp::whisper-cpp INTERFACE CUDA::cudart_static CUDA::cublas CUDA::cublasLt CUDA::cuda_driver)
            else ()
                target_link_libraries(whisper-cpp::whisper-cpp INTERFACE CUDA::cudart_static CUDA::cublas_static CUDA::cublasLt_static CUDA::cuda_driver)
            endif()
        """)

    def config_options(self):
        if is_apple_os(self):
            del self.options.with_blas
            del self.options.with_cuda
            del self.options.with_vulkan
        else:
            del self.options.metal
            del self.options.no_accelerate
            del self.options.with_coreml
            del self.options.coreml_allow_fallback
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")
        if is_apple_os(self) and not self.options.with_coreml:
            self.options.rm_safe("coreml_allow_fallback")

    def validate(self):
        if self.settings.compiler.cppstd:
            check_min_cppstd(self, self._min_cppstd)
        minimum_version = self._compilers_minimum_version.get(str(self.settings.compiler), False)
        if minimum_version and Version(self.settings.compiler.version) < minimum_version:
            raise ConanInvalidConfiguration(
                f"{self.ref} requires C++{self._min_cppstd}, which your compiler does not support."
            )

    def requirements(self):
        if self.options.get_safe("with_blas"):
            self.requires("openblas/0.3.24")
        if self.options.get_safe("with_openvino"):
            self.requires("openvino/2023.2.0")
        if self.options.get_safe("with_vulkan"):
            self.requires("vulkan-loader/[>=1.3]")

    def build_requirements(self):
        if self.options.get_safe("with_vulkan"):
            self.tool_requires("shaderc/[>=2025.3]")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        deps = CMakeDeps(self)
        deps.set_property("openblas", "cmake_file_name", "BLAS")
        deps.generate()

        tc = CMakeToolchain(self)
        tc.cache_variables["WHISPER_BUILD_TESTS"] = False
        tc.cache_variables["WHISPER_BUILD_EXAMPLES"] = False
        tc.cache_variables["WHISPER_BUILD_SERVER"] = False
        tc.cache_variables["WHISPER_BUILD_IS_DEV"] = False
        tc.cache_variables["WHISPER_ALL_WARNINGS"] = False
        tc.cache_variables["GGML_BUILD_TESTS"] = False
        tc.cache_variables["GGML_BUILD_EXAMPLES"] = False
        if self.options.shared:
            tc.cache_variables["BUILD_SHARED_LIBS"] = True
        tc.cache_variables["WHISPER_SANITIZE_THREAD"] = bool(self.options.sanitize_thread)
        tc.cache_variables["WHISPER_SANITIZE_ADDRESS"] = bool(self.options.sanitize_address)
        tc.cache_variables["WHISPER_SANITIZE_UNDEFINED"] = bool(self.options.sanitize_undefined)

        # A package is built once and run elsewhere: not -march=native, but the
        # instruction sets ggml would otherwise pick, less what is switched off.
        tc.cache_variables["GGML_NATIVE"] = False
        if self.options.no_avx:
            tc.cache_variables["GGML_AVX"] = False
        if self.options.no_avx2:
            tc.cache_variables["GGML_AVX2"] = False
        if self.options.no_fma:
            tc.cache_variables["GGML_FMA"] = False
        if self.options.no_f16c:
            tc.cache_variables["GGML_F16C"] = False

        # TODO: Implement OpenMP support
        tc.cache_variables["GGML_OPENMP"] = False
        tc.cache_variables["GGML_CUDA"] = bool(self.options.get_safe("with_cuda", False))
        tc.cache_variables["GGML_BLAS"] = bool(self.options.get_safe("with_blas", False))
        if self.options.get_safe("with_blas"):
            tc.cache_variables["GGML_BLAS_VENDOR"] = "OpenBLAS"
        if self.options.get_safe("with_vulkan"):
            tc.cache_variables["GGML_VULKAN"] = True
            glslc = os.path.join(self.dependencies.build["shaderc"].cpp_info.bindir, "glslc")
            tc.cache_variables["Vulkan_GLSLC_EXECUTABLE"] = glslc.replace("\\", "/")
        if self.options.get_safe("with_openvino"):
            tc.cache_variables["WHISPER_OPENVINO"] = True

        if is_apple_os(self):
            if self.options.no_accelerate:
                tc.cache_variables["GGML_ACCELERATE"] = False
            if self.options.with_coreml:
                tc.cache_variables["WHISPER_COREML"] = True
                if self.options.coreml_allow_fallback:
                    tc.cache_variables["WHISPER_COREML_ALLOW_FALLBACK"] = True
            tc.cache_variables["GGML_METAL"] = bool(self.options.get_safe("metal", False))
            # The shader library is part of the binary, not a file next to it.
            tc.cache_variables["GGML_METAL_EMBED_LIBRARY"] = True

        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        rm(self, "*.cmake", self.package_folder, recursive=True)
        rm(self, "*.pc", self.package_folder, recursive=True)
        copy(self, "*", os.path.join(self.source_folder, "models"), os.path.join(self.package_folder, "res", "models"))
        if self.options.get_safe("with_cuda") and not self.options.shared:
            save(self, os.path.join(self.package_folder, "lib", "cmake", "whisper-cpp-cuda-static.cmake"), self._cuda_build_module)

    def package_info(self):
        self.cpp_info.libs = ["whisper", "parakeet", "ggml", "ggml-base", "ggml-cpu"]
        if self.options.get_safe("with_vulkan"):
            self.cpp_info.libs.append("ggml-vulkan")
            self.cpp_info.requires.append("vulkan-loader::vulkan-loader")
        if self.options.get_safe("with_cuda"):
            self.cpp_info.libs.append("ggml-cuda")
        if self.options.get_safe("with_blas"):
            self.cpp_info.libs.append("ggml-blas")
            self.cpp_info.requires.append("openblas::openblas")
        if self.options.get_safe("with_openvino"):
            self.cpp_info.requires.append("openvino::Runtime")
        self.cpp_info.resdirs = ["res"]

        if is_apple_os(self):
            if not self.options.no_accelerate:
                self.cpp_info.frameworks.append("Accelerate")
            if self.options.with_coreml:
                self.cpp_info.frameworks.append("CoreML")
            if self.options.get_safe("metal"):
                self.cpp_info.frameworks.extend(["CoreFoundation", "Foundation", "Metal", "MetalKit"])
                self.cpp_info.libs.append("ggml-metal")
        elif self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs.extend(["dl", "m", "pthread"])

        if self.options.get_safe("with_cuda") and not self.options.shared:
            self.cpp_info.builddirs.append(os.path.join("lib", "cmake"))
            module_path = os.path.join("lib", "cmake", "whisper-cpp-cuda-static.cmake")
            self.cpp_info.set_property("cmake_build_modules", [module_path])
