import os
import shutil
import subprocess

from conan import ConanFile
from conan.errors import ConanException, ConanInvalidConfiguration
from conan.tools.files import download

required_conan_version = ">=2.1"


# Qt's own prebuilt kits, from the repository its online installer reads, in
# place of conan-center's recipe, which builds Qt from source (hours). Only the
# archives the editor needs: qtbase, qtsvg, qtdeclarative, and on Linux
# qtwayland and Qt's ICU. conandata.yml is written by ../update.py.
#
# The kit is used through Qt's own CMake package (relocatable), not through
# CMakeDeps: qt_add_* and the tool targets (moc, qmlimportscanner,
# macdeployqt) come with it and nowhere else.
class QtConan(ConanFile):
    name = "qt"
    description = "Qt 6 (Qt's prebuilt desktop kits)"
    topics = ("qt", "gui", "qml")
    url = "https://download.qt.io/online/qtsdkrepository"
    homepage = "https://www.qt.io"
    license = "LGPL-3.0-only"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def _archives(self):
        kits = self.conan_data["sources"][self.version].get(str(self.settings.os), {})
        return kits.get(str(self.settings.arch)) or kits.get("universal")

    def validate(self):
        if not self._archives():
            raise ConanInvalidConfiguration(
                f"Qt {self.version} has no prebuilt kit for "
                f"{self.settings.os}/{self.settings.arch}")
        # The kits are built with MSVC on Windows and against libstdc++ on
        # Linux; another ABI links but does not run.
        if self.settings.os == "Windows" and self.settings.compiler != "msvc":
            raise ConanInvalidConfiguration("Qt's Windows kit is MSVC's")
        if (self.settings.os == "Linux"
                and str(self.settings.compiler.get_safe("libcxx")) != "libstdc++11"):
            raise ConanInvalidConfiguration("Qt's Linux kits link libstdc++ (the C++11 ABI)")

    def package_id(self):
        # A download: one kit whatever the compiler and build type (the
        # Windows kit carries both release and debug libraries).
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        for archive in self._archives():
            download(self, archive["url"], os.path.basename(archive["url"]),
                     sha256=archive["sha256"])

    def package(self):
        for archive in self._archives():
            destination = os.path.normpath(
                os.path.join(self.package_folder, archive["destination"]))
            os.makedirs(destination, exist_ok=True)
            self._extract(os.path.join(self.build_folder, os.path.basename(archive["url"])),
                          destination)

    def _extract(self, archive, destination):
        # Conan has no 7z. bsdtar first: Windows' and macOS's tar are bsdtar,
        # and it keeps the archives' symbolic links, some of which 7-Zip
        # refuses as "dangerous" (a link through another link) unless told
        # -snld, an option older 7-Zips do not know. The system's tar by its
        # path: under Git's bash a bare `tar` is GNU tar, which reads no .7z
        # and takes "C:" for a remote host.
        tars = ["bsdtar"]
        if self.settings_build.os == "Windows":
            tars.append(os.path.join(os.environ.get("SystemRoot", r"C:\Windows"),
                                     "System32", "tar.exe"))
        elif self.settings_build.os == "Macos":
            tars.append("/usr/bin/tar")
        for tar in tars:
            if shutil.which(tar):
                self.run(f'"{tar}" -xf "{archive}" -C "{destination}"')
                return
        for sevenzip in ("7zz", "7z", "7za"):
            if not shutil.which(sevenzip):
                continue
            for flags in (["-snld"], []):
                command = [sevenzip, "x", "-y", *flags, f"-o{destination}", archive]
                if subprocess.run(command, stdout=subprocess.DEVNULL).returncode == 0:
                    return
            raise ConanException(f"{sevenzip} could not extract {archive}")
        raise ConanException(
            "Extracting Qt's .7z archives needs bsdtar (libarchive-tools) or 7-Zip")

    def package_info(self):
        # Qt's own Qt6Config.cmake, found through CMAKE_PREFIX_PATH.
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.builddirs = [os.path.join("lib", "cmake")]
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = ["lib"]
        self.cpp_info.bindirs = ["bin"]
