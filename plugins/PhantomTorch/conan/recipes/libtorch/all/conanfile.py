import os
import re

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, download, get, rmdir, save

required_conan_version = ">=2.1"


# PyTorch's own prebuilt libtorch, as download.pytorch.org publishes it, in
# place of conan-center's recipe, which builds it from source (hours, and its
# abseil does not build with GCC 16). conandata.yml is written by ../update.py.
#
# device picks the build: "cpu" or one of the GPU lines PyTorch publishes for
# the version ("cu132", "cu134", "cu135", "rocm10.1", "rocm10.2" for 2.16).
# The archives are shared libraries. Linux's have their GPU runtimes inside
# (cuDNN, cuBLAS, ...), so nothing has to be installed to use them. Windows'
# CUDA ones have none of them: CUDA of that version, cuDNN and CUPTI have to be
# there where it runs, or libtorch does not load at all.
#
# Neither needs the CUDA toolkit to build, which libtorch's own
# TorchConfig.cmake would look for: that file is not used. The libraries are
# named here instead, with the two things it adds that a consumer must not
# lose (see package_info).
class LibtorchConan(ConanFile):
    name = "libtorch"
    description = "LibTorch, PyTorch's C++ library (PyTorch's prebuilt archives)"
    topics = ("pytorch", "torch", "machine-learning", "deep-learning")
    url = "https://pytorch.org/get-started/locally/"
    homepage = "https://pytorch.org"
    license = "BSD-3-Clause"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"device": ["ANY"]}
    default_options = {"device": "cpu"}

    # Libraries of the archive that are PyTorch's own tests, not the library.
    _TEST_LIBRARIES = ("aoti_custom_ops", "backend_with_compiler",
                       "jitbackend_test", "torchbind_test")

    @property
    def _device(self):
        return str(self.options.device)

    @property
    def _gpu(self):
        # The GPU line's own libraries: CUDA as torch_cuda / c10_cuda, ROCm as
        # torch_hip / c10_hip (HIP keeps the CUDA API, so code still says cuda).
        if self._device.startswith("cu"):
            return "cuda"
        if self._device.startswith("rocm"):
            return "hip"
        return None

    def _source(self):
        devices = self.conan_data["sources"][self.version]["devices"]
        return (devices.get(self._device, {})
                .get(str(self.settings.os), {})
                .get(str(self.settings.arch)))

    def validate(self):
        devices = self.conan_data["sources"][self.version]["devices"]
        platform = f"{self.settings.os}/{self.settings.arch}"
        if self._device not in devices:
            raise ConanInvalidConfiguration(
                f"libtorch {self.version} has no device '{self._device}' "
                f"(PyTorch publishes: {', '.join(devices)})")
        source = self._source()
        if not source:
            offered = [d for d, platforms in devices.items()
                       if (platforms.get(str(self.settings.os), {})
                           .get(str(self.settings.arch)))]
            raise ConanInvalidConfiguration(
                f"PyTorch publishes no libtorch {self.version} {self._device} for "
                f"{platform}" + (f" (only: {', '.join(offered)})" if offered else ""))
        if not source.get("sha256"):
            raise ConanInvalidConfiguration(
                f"libtorch {self.version} {self._device} for {platform} is not hashed "
                f"yet: python3 update.py {self.version} --hash {self._device} "
                "(in plugins/PhantomTorch/conan/recipes/libtorch)")
        # The archives are built with MSVC's release runtime on Windows and
        # against libstdc++ (the C++11 ABI) on Linux; another ABI links but
        # does not run. PyTorch no longer publishes a debug archive.
        if self.settings.os == "Windows":
            if self.settings.compiler != "msvc":
                raise ConanInvalidConfiguration("libtorch's Windows archives are MSVC's")
            if str(self.settings.compiler.get_safe("runtime_type")) == "Debug":
                raise ConanInvalidConfiguration(
                    "libtorch's Windows archives use the release runtime (/MD); "
                    "build Release or RelWithDebInfo")
        if (self.settings.os == "Linux"
                and str(self.settings.compiler.get_safe("libcxx")) != "libstdc++11"):
            raise ConanInvalidConfiguration("libtorch's Linux archives link libstdc++ "
                                            "(the C++11 ABI)")

    def package_id(self):
        # A download: one archive whatever the compiler and build type.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        get(self, **self._source(), strip_root=True)
        for licence in self.conan_data["sources"][self.version]["licenses"]:
            download(self, licence["url"], os.path.join("licenses",
                                                        os.path.basename(licence["url"])),
                     sha256=licence["sha256"])

    def package(self):
        src = self.build_folder
        dst = self.package_folder
        copy(self, "*", os.path.join(src, "licenses"), os.path.join(dst, "licenses"))
        copy(self, "*", os.path.join(src, "include"), os.path.join(dst, "include"))
        copy(self, "build-*", src, dst)
        # Kept for package_info, which reads the targets' definitions from it.
        copy(self, "Caffe2Targets*.cmake", os.path.join(src, "share", "cmake", "Caffe2"),
             os.path.join(dst, "share", "cmake", "Caffe2"))
        excluded = [f"*{name}*" for name in self._TEST_LIBRARIES]
        # Everything else in lib/: what libtorch links, and what it opens by
        # name at run time (cuDNN's engines, NVRTC's builtins: Linux's GPU archives).
        copy(self, "*", os.path.join(src, "lib"), os.path.join(dst, "lib"),
             excludes=excluded)
        rmdir(self, os.path.join(dst, "lib", "libshm"))
        rmdir(self, os.path.join(dst, "lib", "libshm_windows"))
        # Where the libraries are (to vendor them beside a plugin) and which
        # device line they are, for the consumer's CMake.
        save(self, os.path.join(dst, "share", "cmake", "libtorch-paths.cmake"),
             'set(TORCH_LIBRARY_DIR "${CMAKE_CURRENT_LIST_DIR}/../../lib")\n'
             f'set(TORCH_DEVICE "{self._device}")\n')

    def _upstream_definitions(self, target):
        # The definitions libtorch's own CMake package gives a target, as its
        # Caffe2Targets.cmake says (USE_DISTRIBUTED, USE_RPC, ... -- they differ
        # by platform and device, so they are read, not written down here).
        path = os.path.join(self.package_folder, "share", "cmake", "Caffe2",
                            "Caffe2Targets.cmake")
        if not os.path.exists(path):
            return []
        with open(path) as stream:
            text = stream.read()
        block = re.search(rf"set_target_properties\({target} PROPERTIES(.*?)\n\)", text, re.S)
        if not block:
            return []
        found = re.search(r'INTERFACE_COMPILE_DEFINITIONS "([^"]*)"', block.group(1))
        if not found:
            return []
        return [d for d in found.group(1).split(";") if d and "$<" not in d]

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "Torch")
        self.cpp_info.set_property("cmake_target_name", "Torch::Torch")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("share", "cmake", "libtorch-paths.cmake")])
        if self.settings.os == "Windows":
            # The DLLs sit beside the import libraries in lib/.
            self.cpp_info.bindirs = ["lib"]

        def component(name, requires=()):
            c = self.cpp_info.components[name]
            c.set_property("cmake_target_name", f"Torch::{name}")
            c.libs = [name]
            c.requires = list(requires)
            c.defines = self._upstream_definitions(name)
            c.includedirs = ["include"]
            if self.settings.os == "Windows":
                c.bindirs = ["lib"]
            return c

        component("c10")
        torch_cpu = component("torch_cpu", ["c10"])
        if self.settings.os == "Linux":
            torch_cpu.system_libs = ["pthread", "dl", "rt", "m"]
        torch_requires = ["torch_cpu"]
        if self._gpu:
            component(f"c10_{self._gpu}", ["c10"])
            gpu = component(f"torch_{self._gpu}", ["torch_cpu", f"c10_{self._gpu}"])
            torch_requires.append(f"torch_{self._gpu}")
            if self._gpu == "cuda" and self.settings.os == "Windows":
                # A consumer calls nothing in torch_cuda directly, so MSVC would
                # not link it, and the CUDA kernels it registers when loaded
                # would never be there. libtorch's own CMake package names this
                # symbol for the same reason (caffe2/CMakeLists.txt).
                gpu.sharedlinkflags = ["-INCLUDE:?warp_size@cuda@at@@YAHXZ"]
                gpu.exelinkflags = ["-INCLUDE:?warp_size@cuda@at@@YAHXZ"]

        torch = component("torch", torch_requires)
        # The C++ frontend's headers (torch/torch.h) are in their own folder.
        torch.includedirs = ["include", os.path.join("include", "torch", "csrc", "api",
                                                     "include")]
        if self.settings.os == "Linux":
            # libtorch.so is a stub that only names torch_cpu and the GPU line's
            # torch_cuda / torch_hip: nothing references it, and a linker that
            # drops unreferenced libraries (--as-needed, Ubuntu's default) drops
            # it and with it the GPU kernels. libtorch's own CMake package wraps
            # it in --no-as-needed for the same reason.
            torch.sharedlinkflags = ["-Wl,--no-as-needed"]
            torch.exelinkflags = ["-Wl,--no-as-needed"]
