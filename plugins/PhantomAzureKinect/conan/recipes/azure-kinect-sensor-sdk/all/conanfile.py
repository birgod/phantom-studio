import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get, save

required_conan_version = ">=2.1"


# Microsoft's prebuilt Sensor SDK, from its NuGet package. The repository is
# archived and hard to build now, and the depth engine it needs -- which turns
# the camera's raw frames into depth -- is a binary only in any case. The
# package's LICENSE.txt allows what REDIST.txt lists, which is every library
# packaged here, to be shipped with an application.
class AzureKinectSensorSdkConan(ConanFile):
    name = "azure-kinect-sensor-sdk"
    description = "Azure Kinect Sensor SDK: Azure Kinect DK cameras (prebuilt)"
    topics = ("azure-kinect", "k4a", "depth-camera", "rgbd", "tof")
    url = "https://github.com/microsoft/Azure-Kinect-Sensor-SDK"
    homepage = "https://github.com/microsoft/Azure-Kinect-Sensor-SDK"
    license = "LicenseRef-Microsoft-Azure-Kinect-Sensor-SDK"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def validate(self):
        supported = {"Windows": ("x86_64",), "Linux": ("x86_64", "armv8")}
        if str(self.settings.arch) not in supported.get(str(self.settings.os), ()):
            raise ConanInvalidConfiguration(
                f"The Azure Kinect Sensor SDK has no build for "
                f"{self.settings.os}/{self.settings.arch}"
            )

    def package_id(self):
        # A binary download: the compiler and build type change nothing.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        get(self, **self.conan_data["sources"][self.version])

    def package(self):
        src = self.build_folder
        dst = self.package_folder
        licenses = os.path.join(dst, "licenses")
        for notice in ("LICENSE.txt", "REDIST.txt", "ThirdPartyNotices.txt"):
            copy(self, notice, src, licenses)
        copy(self, "*.h", os.path.join(src, "build", "native", "include"),
             os.path.join(dst, "include"))
        copy(self, "*.hpp", os.path.join(src, "build", "native", "include"),
             os.path.join(dst, "include"))

        if self.settings.os == "Windows":
            libs = os.path.join(src, "lib", "native", "amd64", "release")
            copy(self, "*.lib", libs, os.path.join(dst, "lib"))
            copy(self, "*.dll", libs, os.path.join(dst, "bin"))
            runtime = "bin"
            depth_engine = "bin/depthengine_2_0.dll"
        else:
            arch = "x64" if self.settings.arch == "x86_64" else "arm64"
            libs = os.path.join(src, "linux", "lib", "native", arch, "release")
            lib = os.path.join(dst, "lib")
            for name in ("k4a", "k4arecord"):
                copy(self, f"lib{name}.so.{self.version}", libs, lib)
                # The name the linker looks for, and the soname, which the
                # package leaves out.
                major_minor = ".".join(str(self.version).split(".")[:2])
                os.symlink(f"lib{name}.so.{self.version}",
                           os.path.join(lib, f"lib{name}.so.{major_minor}"))
                os.symlink(f"lib{name}.so.{major_minor}",
                           os.path.join(lib, f"lib{name}.so"))
            # libk4a dlopens the depth engine by name, and its own runpath is
            # $ORIGIN/libk4a1.4 -- where its Debian package installs it.
            copy(self, "libdepthengine.so.2.0", libs, os.path.join(lib, "libk4a1.4"))
            runtime = "lib"
            depth_engine = "lib/libk4a1.4/libdepthengine.so.2.0"

        save(self, os.path.join(dst, "lib", "cmake", "azure-kinect-sensor-sdk-vars.cmake"),
             f"set(AZURE_KINECT_RUNTIME_DIR \"${{CMAKE_CURRENT_LIST_DIR}}/../../{runtime}\")\n"
             f"set(AZURE_KINECT_DEPTH_ENGINE \"${{CMAKE_CURRENT_LIST_DIR}}/../../{depth_engine}\")\n")

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "azure-kinect-sensor-sdk")
        self.cpp_info.set_property("cmake_target_name",
                                   "azure-kinect-sensor-sdk::azure-kinect-sensor-sdk")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("lib", "cmake", "azure-kinect-sensor-sdk-vars.cmake")])
        self.cpp_info.libs = ["k4a", "k4arecord"]
