import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Intel's denoiser for path traced pictures, as its release has it built: with
# the CPU and the Metal device, which it opens by itself from beside it.
#
# Without the TBB (2023.1) the release has: OpenUSD's and Open3D's, which is
# 2021.12, has all that the CPU device asks for, and a process can only hold one.
class OpenImageDenoiseConan(ConanFile):
    name = "openimagedenoise"
    description = "Denoising of path traced pictures"
    topics = ("rendering", "denoising")
    homepage = "https://www.openimagedenoise.org"
    license = "Apache-2.0"
    settings = "os", "arch"
    package_type = "shared-library"

    def requirements(self):
        self.requires("onetbb/2021.12.0", options={"tbbmalloc": False, "tbbbind": False})

    @property
    def _binary(self):
        return self.conan_data["binaries"][self.version].get(
            str(self.settings.os), {}).get(str(self.settings.arch))

    def validate(self):
        if not self._binary:
            raise ConanInvalidConfiguration(
                f"no build for {self.settings.os} {self.settings.arch}")

    def build(self):
        get(self, **self._binary, strip_root=True)

    def package(self):
        copy(self, "*", src=os.path.join(self.build_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))
        copy(self, "libOpenImageDenoise*.dylib", src=os.path.join(self.build_folder, "lib"),
             dst=os.path.join(self.package_folder, "lib"))
        for name in ("LICENSE.txt", "third-party-programs*.txt"):
            copy(self, name, src=os.path.join(self.build_folder, "doc"),
                 dst=os.path.join(self.package_folder, "licenses"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "OpenImageDenoise")
        self.cpp_info.set_property("cmake_target_name", "OpenImageDenoise::OpenImageDenoise")
        self.cpp_info.libs = ["OpenImageDenoise"]
        self.cpp_info.requires = ["onetbb::libtbb"]
