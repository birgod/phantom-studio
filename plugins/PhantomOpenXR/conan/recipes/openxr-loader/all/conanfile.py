import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, replace_in_file, rmdir

required_conan_version = ">=2.1"


# Not on conan-center. The Khronos loader and its headers, static: it finds the
# machine's runtime by itself (the active_runtime manifests, XR_RUNTIME_JSON), so
# nothing about which headset is decided here.
class OpenXrLoaderConan(ConanFile):
    name = "openxr-loader"
    description = "The Khronos OpenXR loader and headers"
    topics = ("openxr", "vr", "xr")
    homepage = "https://github.com/KhronosGroup/OpenXR-SDK"
    license = "Apache-2.0 OR MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {"fPIC": [True, False]}
    default_options = {"fPIC": True}
    package_type = "static-library"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        # ⚠️ How a window is presented, which only the SDK's samples ask: its build
        # stops without the X11 or Wayland headers, even for the loader alone.
        replace_in_file(self, os.path.join(self.source_folder, "src",
                                           "CMakeLists.txt"),
                        "include(presentation)", "")

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["DYNAMIC_LOADER"] = False
        tc.cache_variables["BUILD_TESTS"] = False
        tc.cache_variables["BUILD_WITH_SYSTEM_JSONCPP"] = False
        tc.cache_variables["BUILD_API_LAYERS"] = False
        tc.cache_variables["BUILD_SDK_TESTS"] = False
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*", src=os.path.join(self.source_folder, "LICENSES"),
             dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "openxr-loader")
        self.cpp_info.set_property("cmake_target_name",
                                   "openxr-loader::openxr-loader")
        self.cpp_info.libs = [
            "openxr_loaderd" if self.settings.os == "Windows"
            and self.settings.build_type == "Debug" else "openxr_loader"
        ]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["dl", "pthread", "m"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["advapi32", "pathcch"]
