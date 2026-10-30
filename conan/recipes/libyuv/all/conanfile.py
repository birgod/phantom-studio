import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches
from conan.tools.scm import Git

required_conan_version = ">=2.1"


# Local so it can follow upstream: libyuv bumps its version on nearly every
# commit and conan-center trails it. Built by upstream's own CMake, patched only
# where it does not assemble (conandata.yml); only the library target is built,
# so the tools and the shared copy it also defines are never compiled.
class LibyuvConan(ConanFile):
    name = "libyuv"
    description = "YUV scaling and conversion"
    topics = ("yuv", "color-conversion", "scaling", "chromium")
    homepage = "https://chromium.googlesource.com/libyuv/libyuv/"
    license = "BSD-3-Clause"
    settings = "os", "arch", "compiler", "build_type"
    # The JPEG decoder is behind MJPGToARGB (webcam frames).
    options = {
        "with_jpeg": [False, "libjpeg-turbo"],
    }
    default_options = {
        "with_jpeg": "libjpeg-turbo",
    }
    # Upstream defines no DLL exports for MSVC, and its CMake builds every
    # object position-independent, so there is no fPIC to choose.
    package_type = "static-library"

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        if self.options.with_jpeg == "libjpeg-turbo":
            self.requires("libjpeg-turbo/[>=3.0.3 <4]")

    def source(self):
        data = self.conan_data["sources"][self.version]
        Git(self).fetch_commit(url=data["url"], commit=data["commit"])
        apply_conandata_patches(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["UNIT_TEST"] = False
        if self.options.with_jpeg:
            # Upstream builds without JPEG, saying nothing, when none is found.
            tc.cache_variables["CMAKE_REQUIRE_FIND_PACKAGE_JPEG"] = True
        else:
            tc.cache_variables["LIBYUV_DISABLE_JPEG"] = True
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build(target="yuv")

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*.h", src=os.path.join(self.source_folder, "include"), dst=os.path.join(self.package_folder, "include"))
        for pattern in ("*.a", "*.lib"):
            copy(self, pattern, src=self.build_folder, dst=os.path.join(self.package_folder, "lib"), keep_path=False)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "libyuv")
        self.cpp_info.set_property("cmake_target_name", "libyuv::libyuv")
        self.cpp_info.libs = ["yuv"]
        if self.options.with_jpeg == "libjpeg-turbo":
            self.cpp_info.requires = ["libjpeg-turbo::jpeg"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
