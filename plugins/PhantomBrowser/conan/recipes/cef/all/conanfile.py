import os
import textwrap

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rm, save

required_conan_version = ">=2.1"


# The Chromium Embedded Framework, as its project builds it (building Chromium
# takes hours and 100 GB; conan-center has no recipe). Its C++ wrapper comes as
# source and is built here.
#
# The package:
#   include/, lib/   what a program is built with
#   cef/             what it needs beside it to run: libcef and its data on
#                    Linux and Windows, the framework on macOS (CEF_RUNTIME_DIR)
class CefConan(ConanFile):
    name = "cef"
    description = "Chromium Embedded Framework: web pages inside other applications"
    license = "BSD-3-Clause"
    homepage = "https://github.com/chromiumembedded/cef"
    topics = ("chromium", "browser", "web", "html", "pre-built")
    package_type = "static-library"
    settings = "os", "arch", "compiler", "build_type"
    exports_sources = "CMakeLists.txt"

    @property
    def _key(self):
        return f"{self.settings.os}-{self.settings.arch}"

    def layout(self):
        cmake_layout(self, src_folder="src")

    def validate(self):
        if self._key not in self.conan_data["sources"][self.version]:
            raise ConanInvalidConfiguration(f"{self.ref} has no build for {self._key}")

    @property
    def _cef(self):
        return os.path.join(self.build_folder, "distribution")

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["CEF_SRC_DIR"] = self._cef.replace("\\", "/")
        tc.generate()

    def build(self):
        # One archive for each platform, so not in source().
        get(self, **self.conan_data["sources"][self.version][self._key],
            destination=self._cef, strip_root=True)
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        for name in ("LICENSE.txt", "CREDITS.html"):
            copy(self, name, self._cef, os.path.join(self.package_folder, "licenses"))
        copy(self, "*.h", os.path.join(self._cef, "include"),
             os.path.join(self.package_folder, "include", "include"))
        CMake(self).install()

        release = os.path.join(self._cef, "Release")
        runtime = os.path.join(self.package_folder, "cef")
        if self.settings.os == "Macos":
            copy(self, "*", release, runtime)
        else:
            copy(self, "*", release, runtime,
                 # chrome-sandbox has to belong to root to be of use.
                 excludes=("chrome-sandbox", "bootstrap*.exe", "*.lib"))
            copy(self, "*", os.path.join(self._cef, "Resources"), runtime)
            # The same texts again for each grammatical gender.
            for gender in ("FEMININE", "MASCULINE", "NEUTER"):
                rm(self, f"*_{gender}.pak", os.path.join(runtime, "locales"))
        if self.settings.os == "Windows":
            copy(self, "libcef.lib", release, os.path.join(self.package_folder, "lib"))
            # What a program starts as to have the sandbox: copied under the
            # program's name, beside a library of that name (CEF_BOOTSTRAP).
            copy(self, "bootstrap.exe", release, os.path.join(self.package_folder, "bin"))
        if self.settings.os == "Linux":
            # 1.5 GB with its debug information, 280 MB without.
            strip = self.conf.get("tools.build:compiler_executables", default={}).get("strip", "strip")
            for name in ("libcef.so", "libvk_swiftshader.so"):
                self.run(f'{strip} --strip-unneeded "{os.path.join(runtime, name)}"')

        save(self, os.path.join(self.package_folder, self._cmake_module), textwrap.dedent("""\
            # What a program that uses CEF carries beside itself.
            get_filename_component(CEF_RUNTIME_DIR "${CMAKE_CURRENT_LIST_DIR}/../../cef" ABSOLUTE)
            get_filename_component(CEF_BOOTSTRAP "${CMAKE_CURRENT_LIST_DIR}/../../bin/bootstrap.exe" ABSOLUTE)
            """))

    @property
    def _cmake_module(self):
        return os.path.join("lib", "cmake", "cef-runtime.cmake")

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "cef")
        self.cpp_info.set_property("cmake_target_name", "cef::cef")
        self.cpp_info.set_property("cmake_build_modules", [self._cmake_module])
        self.cpp_info.libs = ["cef_dll_wrapper"]
        self.cpp_info.bindirs = ["cef"]
        if self.settings.os == "Windows":
            self.cpp_info.libs.append("libcef")
            self.cpp_info.system_libs = ["comctl32", "crypt32", "delayimp", "gdi32",
                                         "rpcrt4", "shlwapi", "user32", "wintrust", "ws2_32"]
        elif self.settings.os == "Linux":
            self.cpp_info.libdirs = ["lib", "cef"]
            self.cpp_info.libs.append("cef")
            self.cpp_info.system_libs = ["dl", "pthread"]
        else:
            # The framework is opened by path (CefScopedLibraryLoader).
            self.cpp_info.frameworks = ["AppKit", "Cocoa", "IOSurface"]
