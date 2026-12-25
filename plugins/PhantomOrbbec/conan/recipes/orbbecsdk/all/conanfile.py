import os

from conan import ConanFile
from conan.errors import ConanException, ConanInvalidConfiguration
from conan.tools.files import copy, get, save

required_conan_version = ">=2.1"


# Orbbec's prebuilt SDK, as each release publishes it. Not on conan-center.
# The library is open source (MIT) but builds a dozen vendored dependencies;
# its extensions -- the Femto depth engine, private filters, the frame
# processor -- are binaries only, under Orbbec's own licence (free with Orbbec
# hardware, redistributable bundled with a product; see LICENSE.txt). The SDK
# loads them at run time from "extensions/" beside its own library, so they are
# packaged there, and EXTENSIONS_DIR says where for whoever bundles them.
class OrbbecSdkConan(ConanFile):
    name = "orbbecsdk"
    description = "Orbbec SDK v2: Orbbec depth cameras (prebuilt)"
    topics = ("orbbec", "depth-camera", "rgbd", "tof")
    url = "https://github.com/orbbec/OrbbecSDK_v2"
    homepage = "https://github.com/orbbec/OrbbecSDK_v2"
    license = "MIT", "LicenseRef-Orbbec-Extension"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def _source(self):
        return (
            self.conan_data["sources"][self.version]
            .get(str(self.settings.os), {})
            .get(str(self.settings.arch))
        )

    def validate(self):
        if not self._source():
            raise ConanInvalidConfiguration(
                f"Orbbec SDK {self.version} has no release for "
                f"{self.settings.os}/{self.settings.arch}"
            )

    def package_id(self):
        # A binary download: the compiler and build type change nothing.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        # Not strip_root: a release's archive may hold more than the SDK's
        # folder at its root (the Windows one does).
        get(self, **self._source(), destination="sdk")

    @property
    def _sdk_folder(self):
        root = os.path.join(self.build_folder, "sdk")
        for folder in [root] + sorted(os.path.join(root, name) for name in os.listdir(root)):
            if os.path.isdir(os.path.join(folder, "include")):
                return folder
        raise ConanException(f"No SDK folder (with include/) in {root}")

    def package(self):
        src = self._sdk_folder
        dst = self.package_folder
        licenses = os.path.join(dst, "licenses")
        copy(self, "LICENSE.txt", src, licenses)
        copy(self, "*", os.path.join(src, "licenses"), licenses)
        copy(self, "*.h", os.path.join(src, "include"), os.path.join(dst, "include"))
        copy(self, "*.hpp", os.path.join(src, "include"), os.path.join(dst, "include"))
        # Linux's udev rules, so a user can reach the camera without root.
        copy(self, "*.rules", os.path.join(src, "shared"), os.path.join(dst, "res"))
        lib = os.path.join(src, "lib")
        if self.settings.os == "Windows":
            runtime = "bin"
            copy(self, "OrbbecSDK.lib", lib, os.path.join(dst, "lib"))
            copy(self, "OrbbecSDK.dll", os.path.join(src, "bin"), os.path.join(dst, "bin"))
            copy(self, "*.dll", os.path.join(src, "bin", "extensions"),
                 os.path.join(dst, "bin", "extensions"))
        else:
            runtime = "lib"
            copy(self, "libOrbbecSDK*", lib, os.path.join(dst, "lib"))
            # Without the Physis 257g's stereo depth engine: 92 MB of CUDA
            # libraries and models, for Jetson only, that no other camera uses.
            copy(self, "*", os.path.join(lib, "extensions"),
                 os.path.join(dst, "lib", "extensions"), excludes="stereolib/*")
        save(self, os.path.join(dst, "lib", "cmake", "orbbecsdk-extensions.cmake"),
             "set(ORBBECSDK_EXTENSIONS_DIR "
             f"\"${{CMAKE_CURRENT_LIST_DIR}}/../../{runtime}/extensions\")\n"
             "set(ORBBECSDK_UDEV_RULES "
             "\"${CMAKE_CURRENT_LIST_DIR}/../../res/99-obsensor-libusb.rules\")\n")

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "orbbecsdk")
        self.cpp_info.set_property("cmake_target_name", "orbbecsdk::orbbecsdk")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("lib", "cmake", "orbbecsdk-extensions.cmake")])
        self.cpp_info.libs = ["OrbbecSDK"]
