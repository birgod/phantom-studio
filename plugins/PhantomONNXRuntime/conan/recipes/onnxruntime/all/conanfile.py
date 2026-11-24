import os

from conan import ConanFile
from conan.errors import ConanException, ConanInvalidConfiguration
from conan.tools.files import copy, get, rename, save

required_conan_version = ">=2.1"


# ONNX Runtime's own prebuilt libraries from Microsoft's NuGet packages
# (nuget.org, signed by Microsoft), in place of conan-center's recipe, which
# builds it from source with a dozen dependencies (protobuf, abseil, boost,
# onnx, re2, ...). conandata.yml is written by ../update.py.
#
# device picks the build: "cpu", or the GPU line NuGet publishes ("cuda13" for
# 1.32). The GPU packages carry the CUDA execution provider but not CUDA
# itself: the CUDA runtime and cuDNN of that major version must be installed
# where it runs (the provider is opened at run time; without them a session
# falls back to the CPU or is refused, see PhOnnxSession).
#
# Only the C API crosses the library's boundary (onnxruntime_cxx_api.h is a
# header-only wrapper over it), so the libraries link with any compiler.
class OnnxRuntimeConan(ConanFile):
    name = "onnxruntime"
    description = "ONNX Runtime (Microsoft's prebuilt NuGet packages)"
    topics = ("onnx", "machine-learning", "inference")
    url = "https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime"
    homepage = "https://onnxruntime.ai"
    license = "MIT"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"device": ["ANY"]}
    default_options = {"device": "cpu"}

    @property
    def _device(self):
        return str(self.options.device)

    def _source(self):
        devices = self.conan_data["sources"][self.version]
        return (devices.get(self._device, {})
                .get(str(self.settings.os), {})
                .get(str(self.settings.arch)))

    def validate(self):
        devices = self.conan_data["sources"][self.version]
        if self._device not in devices:
            raise ConanInvalidConfiguration(
                f"ONNX Runtime {self.version} has no device '{self._device}' "
                f"(NuGet publishes: {', '.join(devices)})")
        if not self._source():
            platform = f"{self.settings.os}/{self.settings.arch}"
            offered = [d for d, platforms in devices.items()
                       if (platforms.get(str(self.settings.os), {})
                           .get(str(self.settings.arch)))]
            raise ConanInvalidConfiguration(
                f"ONNX Runtime {self.version} publishes no {self._device} package for "
                f"{platform}" + (f" (only: {', '.join(offered)})" if offered else ""))

    def package_id(self):
        # A download: one package whatever the compiler and build type.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        source = dict(self._source())
        source.pop("rid")
        # A .nupkg is a zip; the name is what tells get() to extract it.
        get(self, **source, filename="onnxruntime.zip")

    def package(self):
        src = self.build_folder
        dst = self.package_folder
        licenses = os.path.join(dst, "licenses")
        copy(self, "LICENSE", src, licenses)
        copy(self, "ThirdPartyNotices.txt", src, licenses)
        # The CPU package keeps its headers in build/, the GPU ones in
        # buildTransitive/.
        for include in ("build", "buildTransitive"):
            for pattern in ("*.h", "*.inc"):
                copy(self, pattern, os.path.join(src, include, "native", "include"),
                     os.path.join(dst, "include"))
        # The library and the execution providers it opens by name at run
        # time (onnxruntime_providers_shared, _cuda, _tensorrt).
        lib = os.path.join(dst, "lib")
        native = os.path.join(src, "runtimes", self._source()["rid"], "native")
        for pattern in ("*.so", "*.dylib", "*.dll", "*.lib"):
            copy(self, pattern, native, lib)
        self._name_by_soname(lib)
        # Where the libraries are (to ship the providers beside a plugin) and
        # which device line they are, for the consumer's CMake.
        save(self, os.path.join(dst, "share", "cmake", "onnxruntime-paths.cmake"),
             'set(ONNXRUNTIME_LIBRARY_DIR "${CMAKE_CURRENT_LIST_DIR}/../../lib")\n'
             f'set(ONNXRUNTIME_DEVICE "{self._device}")\n')

    def _name_by_soname(self, lib):
        # NuGet ships the library under its link name only, but its soname /
        # install name carries the ABI major: a plugin linked against it asks
        # the loader for libonnxruntime.so.1, which would not be there. The
        # file takes that name, and the link name points at it.
        major = self.version.split(".")[0]
        if self.settings.os == "Linux":
            link = "libonnxruntime.so"
            real = soname = f"libonnxruntime.so.{major}"
        elif self.settings.os == "Macos":
            link = "libonnxruntime.dylib"
            real = f"libonnxruntime.{major}.dylib"
            soname = f"@rpath/{real}"
        else:
            return
        path = os.path.join(lib, link)
        with open(path, "rb") as library:
            if soname.encode() + b"\0" not in library.read():
                raise ConanException(f"{link} does not name itself {soname}")
        rename(self, path, os.path.join(lib, real))
        os.symlink(real, path)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "onnxruntime")
        self.cpp_info.set_property("cmake_target_name", "onnxruntime::onnxruntime")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("share", "cmake", "onnxruntime-paths.cmake")])
        self.cpp_info.libs = ["onnxruntime"]
        if self.settings.os == "Windows":
            # The DLLs sit beside the import library in lib/.
            self.cpp_info.bindirs = ["lib"]
