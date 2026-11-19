import os
import textwrap

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, download, rm, save, unzip
from conan.tools.layout import basic_layout
from conan.tools.scm import Version

required_conan_version = ">=2.1"


# Python for PhantomPython to embed and carry. conan-center's recipe stops at
# 3.12 and builds CPython from source; this one packages python.org's own
# Windows build (its "python" NuGet package), so the interpreter the plugin
# carries is the one a person installs from python.org, ABI and all: wheels
# from PyPI load in it, and so do the packages of an installed Python of the
# same version. Windows x64 only for now; elsewhere the plugin builds against
# the system's Python.
#
# Laid out as the installer lays Python out, under bin/ (as conan-center's
# recipe does on Windows): python.exe, pythonXY.dll, DLLs/, Lib/, include/,
# libs/. CPYTHON_HOME, set by the CMake build module, is that folder.
class CPythonConan(ConanFile):
    name = "cpython"
    description = "Python is a programming language that lets you work quickly and integrate systems more effectively."
    license = "PSF-2.0"
    homepage = "https://www.python.org"
    topics = ("python", "cpython", "language", "script", "embedding", "pre-built")
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    @property
    def _version_suffix(self):
        v = Version(self.version)
        return f"{v.major}{v.minor}"

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        # The same files whichever compiler or configuration consumes them.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def validate(self):
        if self.settings.os != "Windows" or self.settings.arch != "x86_64":
            raise ConanInvalidConfiguration(
                f"{self.ref} packages python.org's Windows x64 build only")

    def source(self):
        data = self.conan_data["sources"][self.version]
        archive = os.path.join(self.source_folder, "python.nupkg")
        download(self, data["url"], archive, sha256=data["sha256"])
        unzip(self, archive, destination=self.source_folder, pattern="tools/*")
        os.remove(archive)

    def build(self):
        pass

    def package(self):
        tools = os.path.join(self.source_folder, "tools")
        home = os.path.join(self.package_folder, "bin")
        copy(self, "LICENSE.txt", tools, os.path.join(self.package_folder, "licenses"))
        for name in ("python.exe", "pythonw.exe", "python3.dll",
                     f"python{self._version_suffix}.dll", "build-details.json"):
            copy(self, name, tools, home)
        for folder in ("DLLs", "Lib", "include"):
            copy(self, "*", os.path.join(tools, folder), os.path.join(home, folder))
        for name in ("python3.lib", f"python{self._version_suffix}.lib"):
            copy(self, name, os.path.join(tools, "libs"), os.path.join(home, "libs"))
        # The application ships the MSVC runtime itself.
        rm(self, "vcruntime*", home)

        save(self, os.path.join(self.package_folder, self._cmake_module), textwrap.dedent("""\
            # Where the interpreter is, laid out as python.org installs it:
            # python.exe, the DLL, DLLs/, Lib/. FindPython is pointed at it, and
            # it is what a consumer copies to carry Python with it.
            get_filename_component(CPYTHON_HOME "${CMAKE_CURRENT_LIST_DIR}/../../bin" ABSOLUTE)
            get_filename_component(CPYTHON_LICENSE "${CMAKE_CURRENT_LIST_DIR}/../../licenses/LICENSE.txt" ABSOLUTE)
            """))

    @property
    def _cmake_module(self):
        return os.path.join("lib", "cmake", "cpython-home.cmake")

    def package_info(self):
        self.cpp_info.includedirs = [os.path.join("bin", "include")]
        self.cpp_info.libdirs = [os.path.join("bin", "libs")]
        self.cpp_info.bindirs = ["bin"]
        self.cpp_info.libs = [f"python{self._version_suffix}"]
        self.cpp_info.set_property("cmake_file_name", "cpython")
        self.cpp_info.set_property("cmake_target_name", "cpython::embed")
        self.cpp_info.set_property("cmake_build_modules", [self._cmake_module])
        self.conf_info.define("user.cpython:pythonhome", os.path.join(self.package_folder, "bin"))
