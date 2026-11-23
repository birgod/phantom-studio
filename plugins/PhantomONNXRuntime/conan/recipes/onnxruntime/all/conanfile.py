import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get, save

required_conan_version = ">=2.1"


# ONNX Runtime's own prebuilt release archives, in place of conan-center's
# recipe, which builds it from source with a dozen dependencies (protobuf,
# abseil, boost, onnx, re2, ...). conandata.yml is written by ../update.py.
#
# device picks the build: "cpu", or a GPU line the release publishes ("cuda12",
# "cuda13" for 1.32). The GPU archives carry the CUDA execution provider but
# not CUDA itself: the CUDA runtime and cuDNN of that major version must be
# installed where it runs (the provider is opened at run time; without them
# a session falls back to the CPU or is refused, see PhOnnxSession).
#
# Only the C API crosses the library's boundary (onnxruntime_cxx_api.h is a
# header-only wrapper over it), so the archives link with any compiler.
class OnnxRuntimeConan(ConanFile):
    name = "onnxruntime"
    description = "ONNX Runtime (Microsoft's prebuilt release archives)"
    topics = ("onnx", "machine-learning", "inference")
    url = "https://github.com/microsoft/onnxruntime"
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
                f"(the release publishes: {', '.join(devices)})")
        if not self._source():
            platform = f"{self.settings.os}/{self.settings.arch}"
            offered = [d for d, platforms in devices.items()
                       if (platforms.get(str(self.settings.os), {})
                           .get(str(self.settings.arch)))]
            raise ConanInvalidConfiguration(
                f"ONNX Runtime {self.version} publishes no {self._device} archive for "
                f"{platform}" + (f" (only: {', '.join(offered)})" if offered else ""))

    def package_id(self):
        # A download: one archive whatever the compiler and build type.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        source = dict(self._source())
        # An entry with "rid" is a NuGet package (nuget.org, signed by
        # Microsoft): a zip laid out as runtimes/<rid>/native and
        # build[Transitive]/native/include rather than the release archive's
        # include/ and lib/. Named .zip here, which is what tells get() to
        # extract it.
        rid = source.pop("rid", None)
        if rid:
            get(self, **source, filename="onnxruntime.zip")
        else:
            get(self, **source, strip_root=True)

    def package(self):
        src = self.build_folder
        dst = self.package_folder
        rid = self._source().get("rid")
        licenses = os.path.join(dst, "licenses")
        copy(self, "LICENSE", src, licenses)
        copy(self, "ThirdPartyNotices.txt", src, licenses)
        if rid:
            # The CPU package keeps its headers in build/, the GPU ones in
            # buildTransitive/.
            for include in ("build", "buildTransitive"):
                copy(self, "*.h", os.path.join(src, include, "native", "include"),
                     os.path.join(dst, "include"))
                copy(self, "*.inc", os.path.join(src, include, "native", "include"),
                     os.path.join(dst, "include"))
            lib = os.path.join(src, "runtimes", rid, "native")
        else:
            copy(self, "*", os.path.join(src, "include"), os.path.join(dst, "include"))
            lib = os.path.join(src, "lib")
        # The library and the execution providers it opens by name at run
        # time (onnxruntime_providers_shared, _cuda, _tensorrt). Not the
        # archive's own CMake and pkg-config files: the package says it.
        for pattern in ("*.so*", "*.dylib", "*.dll", "*.lib"):
            copy(self, pattern, lib, os.path.join(dst, "lib"))
        # Where the libraries are (to ship the providers beside a plugin) and
        # which device line they are, for the consumer's CMake.
        save(self, os.path.join(dst, "share", "cmake", "onnxruntime-paths.cmake"),
             'set(ONNXRUNTIME_LIBRARY_DIR "${CMAKE_CURRENT_LIST_DIR}/../../lib")\n'
             f'set(ONNXRUNTIME_DEVICE "{self._device}")\n')

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "onnxruntime")
        self.cpp_info.set_property("cmake_target_name", "onnxruntime::onnxruntime")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("share", "cmake", "onnxruntime-paths.cmake")])
        self.cpp_info.libs = ["onnxruntime"]
        if self.settings.os == "Windows":
            # The DLLs sit beside the import library in lib/.
            self.cpp_info.bindirs = ["lib"]
