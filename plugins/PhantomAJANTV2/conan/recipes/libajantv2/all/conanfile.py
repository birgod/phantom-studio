import os

from conan import ConanFile
from conan.tools.apple import XCRun, is_apple_os
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import collect_libs, copy, get, rmdir, save

required_conan_version = ">=2.1"


# Not on conan-center. Only the SDK library: the demos, tools, tests and Linux
# kernel driver are separate products, and 3rd-party plugin loading (which
# fetches mbedtls at build time) is left out.
class LibAjaNtv2Conan(ConanFile):
    name = "libajantv2"
    description = "AJA NTV2 SDK for AJA video I/O hardware"
    topics = ("aja", "ntv2", "sdi", "video")
    homepage = "https://github.com/aja-video/libajantv2"
    license = "MIT"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # The project's shared build hands its consumers the defines it builds
    # itself with (AJADLL_BUILD), so only the static one is offered.
    package_type = "static-library"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def validate(self):
        if self.settings.compiler.cppstd:
            check_min_cppstd(self, "11")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        # Its Windows system-info code jumps to one cleanup label across POD
        # declarations, which /permissive- rejects since VS 2022 17.8. On the
        # target: in CMAKE_CXX_FLAGS it comes before -std:c++20, whose implied
        # /permissive- takes it back.
        save(self, os.path.join(self.source_folder, "ajantv2", "CMakeLists.txt"),
             "\nif(MSVC)\n"
             "    target_compile_options(ajantv2 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/Zc:gotoScope->)\n"
             "endif()\n", append=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["AJANTV2_BUILD_OPENSOURCE"] = True
        tc.cache_variables["AJANTV2_BUILD_SHARED"] = False
        tc.cache_variables["AJANTV2_DISABLE_DEMOS"] = True
        tc.cache_variables["AJANTV2_DISABLE_DRIVER"] = True
        tc.cache_variables["AJANTV2_DISABLE_TESTS"] = True
        tc.cache_variables["AJANTV2_DISABLE_TOOLS"] = True
        tc.cache_variables["AJANTV2_DISABLE_PLUGIN_LOAD"] = True
        tc.cache_variables["AJA_INSTALL_HEADERS"] = True
        tc.cache_variables["AJA_INSTALL_CMAKE"] = False
        tc.cache_variables["AJA_INSTALL_MISC"] = False
        tc.cache_variables["AJA_INSTALL_SOURCES"] = False
        if self.settings.compiler != "msvc":
            # Its sources predate C++20 (compound assignment to volatile,
            # arithmetic between enums): a hundred warnings that are the SDK's
            # to fix, and would bury ours in the build log.
            tc.extra_cflags.append("-w")
            tc.extra_cxxflags.append("-w")
        if is_apple_os(self):
            # The project parses the SDK directory name, which CMake 4 leaves
            # empty unless someone selected an SDK.
            tc.cache_variables["CMAKE_OSX_SYSROOT"] = XCRun(self).sdk_path
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build(target="ajantv2")

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        # The exported targets keep their link libraries behind
        # BUILD_INTERFACE, so they do not link from an install; described below.
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "ajantv2")
        self.cpp_info.set_property("cmake_target_name", "AJA::ajantv2")
        # Named after the MSVC toolset and runtime on Windows, "d" in Debug.
        self.cpp_info.libs = collect_libs(self)

        include = os.path.join("include", "libajantv2")
        self.cpp_info.includedirs = [include, os.path.join(include, "ajantv2", "includes")]

        # What the project's target makes PUBLIC: its headers pick the platform
        # and the export macros from these.
        self.cpp_info.defines = [
            "AJA_USE_CPLUSPLUS11",
            "NTV2_USE_CPLUSPLUS11",
            "NTV2_PREVENT_PLUGIN_LOAD",
            "AJASTATIC",
        ]
        if self.settings.build_type == "Debug":
            self.cpp_info.defines.append("AJA_DEBUG")

        if self.settings.os == "Windows":
            self.cpp_info.includedirs.append(os.path.join(include, "ajantv2", "src", "win"))
            self.cpp_info.defines += [
                "AJA_WINDOWS", "MSWindows", "WIN32_LEAN_AND_MEAN",
                "_CRT_SECURE_NO_WARNINGS", "_SCL_SECURE_NO_WARNINGS",
                "_WINSOCK_DEPRECATED_NO_WARNINGS", "AJA_NO_AUTOIMPORT",
            ]
            self.cpp_info.system_libs = [
                "advapi32", "comctl32", "netapi32", "odbc32", "psapi", "rpcrt4",
                "setupapi", "shell32", "shlwapi", "user32", "wbemuuid", "winmm",
                "ws2_32", "wsock32", "bcrypt",
            ]
        elif self.settings.os == "Linux":
            self.cpp_info.includedirs.append(os.path.join(include, "ajantv2", "src", "lin"))
            self.cpp_info.defines += ["AJALinux", "AJA_LINUX"]
            self.cpp_info.system_libs = ["rt", "pthread", "dl", "udev"]
        elif is_apple_os(self):
            self.cpp_info.includedirs.append(os.path.join(include, "ajantv2", "src", "mac"))
            self.cpp_info.defines += ["AJAMac", "AJA_MAC"]
            self.cpp_info.frameworks = ["CoreFoundation", "Foundation", "IOKit"]
