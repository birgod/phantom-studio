import glob
import os
import shutil
import tarfile
import textwrap

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, download, rm, rmdir, save, unzip
from conan.tools.layout import basic_layout
from conan.tools.scm import Version

required_conan_version = ">=2.1"


# Python for PhantomPython to embed and carry: python-build-standalone's
# relocatable builds, the ones uv installs. One source for every platform, so
# scripts meet the same version everywhere, and wheels from PyPI load in it
# (manylinux on glibc 2.17 and later, macOS 11 and later, MSVC on Windows).
# conan-center's recipe stops at 3.12 and builds CPython from source.
#
# The package is the build as it installs (python/: bin/ and lib/ on Linux and
# macOS, python.exe and Lib/ on Windows), less what a show never runs (Tk and
# IDLE, the test modules, manual pages), and licenses/: Python's and those of
# the libraries linked into it (OpenSSL, SQLite, ...), read from the release's
# full archive because the install archive carries only Python's.
class CPythonConan(ConanFile):
    name = "cpython"
    description = "Python is a programming language that lets you work quickly and integrate systems more effectively."
    license = "PSF-2.0"
    homepage = "https://github.com/astral-sh/python-build-standalone"
    topics = ("python", "cpython", "language", "script", "embedding", "pre-built")
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    @property
    def _key(self):
        return f"{self.settings.os}-{self.settings.arch}"

    @property
    def _xy(self):
        v = Version(self.version)
        return f"{v.major}.{v.minor}"

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        # The same files whichever compiler or configuration consumes them.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def validate(self):
        if self._key not in self.conan_data["sources"][self.version]:
            raise ConanInvalidConfiguration(
                f"{self.ref} has no python-build-standalone build for {self._key}")

    def build_requirements(self):
        # For the full archive, which is .tar.zst.
        self.tool_requires("zstd/1.5.7")

    def build(self):
        data = self.conan_data["sources"][self.version][self._key]
        archive = os.path.join(self.build_folder, "install.tar.gz")
        download(self, data["install"]["url"], archive, sha256=data["install"]["sha256"])
        unzip(self, archive, destination=self.build_folder)
        os.remove(archive)

        full = os.path.join(self.build_folder, "full.tar.zst")
        download(self, data["full"]["url"], full, sha256=data["full"]["sha256"])
        self.run(f'zstd -q -d "{full}" -o full.tar', cwd=self.build_folder)
        os.remove(full)
        licenses = os.path.join(self.build_folder, "licenses")
        with tarfile.open(os.path.join(self.build_folder, "full.tar")) as tar:
            for member in tar.getmembers():
                if member.isfile() and member.name.startswith("python/licenses/"):
                    member.name = os.path.basename(member.name)
                    tar.extract(member, licenses, filter="data")
        os.remove(os.path.join(self.build_folder, "full.tar"))

    def package(self):
        home = os.path.join(self.package_folder, "python")
        copy(self, "*", os.path.join(self.build_folder, "python"), home)
        copy(self, "*", os.path.join(self.build_folder, "licenses"),
             os.path.join(self.package_folder, "licenses"))

        if self.settings.os == "Windows":
            stdlib = os.path.join(home, "Lib")
            rmdir(self, os.path.join(home, "tcl"))
            for pattern in ("_tkinter.pyd", "tcl*.dll", "_test*.pyd", "_ctypes_test.pyd"):
                rm(self, pattern, os.path.join(home, "DLLs"))
            # The application ships the MSVC runtime itself.
            rm(self, "vcruntime*", home)
        else:
            stdlib = os.path.join(home, "lib", f"python{self._xy}")
            rmdir(self, os.path.join(home, "share"))
            lib = os.path.join(home, "lib")
            for folder in glob.glob(os.path.join(lib, "tcl*")) + glob.glob(os.path.join(lib, "tk*")) \
                    + glob.glob(os.path.join(lib, "itcl*")) + glob.glob(os.path.join(lib, "thread*")):
                shutil.rmtree(folder)
            for pattern in ("libtcl*", "libtk*"):
                rm(self, pattern, lib)
            for pattern in ("_tkinter.*", "_xxtestfuzz.*", "_test*"):
                rm(self, pattern, os.path.join(stdlib, "lib-dynload"))
            for name in ("idle3", f"idle{self._xy}"):
                rm(self, name, os.path.join(home, "bin"))
        for folder in ("tkinter", "idlelib", "turtledemo"):
            rmdir(self, os.path.join(stdlib, folder))

        save(self, os.path.join(self.package_folder, self._cmake_module), textwrap.dedent("""\
            # Where the interpreter is, laid out as it installs: FindPython is
            # pointed at it, and it is what a consumer copies to carry Python.
            get_filename_component(CPYTHON_HOME "${CMAKE_CURRENT_LIST_DIR}/../../python" ABSOLUTE)
            get_filename_component(CPYTHON_LICENSES "${CMAKE_CURRENT_LIST_DIR}/../../licenses" ABSOLUTE)
            """))

    @property
    def _cmake_module(self):
        return os.path.join("lib", "cmake", "cpython-home.cmake")

    def package_info(self):
        if self.settings.os == "Windows":
            self.cpp_info.includedirs = [os.path.join("python", "include")]
            self.cpp_info.libdirs = [os.path.join("python", "libs")]
            self.cpp_info.bindirs = ["python"]
            self.cpp_info.libs = [f"python{self._xy.replace('.', '')}"]
        else:
            self.cpp_info.includedirs = [os.path.join("python", "include", f"python{self._xy}")]
            self.cpp_info.libdirs = [os.path.join("python", "lib")]
            self.cpp_info.bindirs = [os.path.join("python", "bin")]
            self.cpp_info.libs = [f"python{self._xy}"]
        self.cpp_info.set_property("cmake_file_name", "cpython")
        self.cpp_info.set_property("cmake_target_name", "cpython::embed")
        self.cpp_info.set_property("cmake_build_modules", [self._cmake_module])
        self.conf_info.define("user.cpython:pythonhome", os.path.join(self.package_folder, "python"))
