import hashlib
import os
import textwrap

from conan import ConanFile
from conan.errors import ConanException, ConanInvalidConfiguration
from conan.tools.files import copy, download, save, unzip
from conan.tools.layout import basic_layout

required_conan_version = ">=2.1"


# The .NET runtime for PhantomDotNet to carry: Microsoft's own build, laid
# out as a dotnet root (host/fxr and shared/Microsoft.NETCore.App), so the
# plugin starts it rather than whatever .NET the machine has -- or does not
# have. The runtime only: the SDK, which compiles scripts, stays the
# author's to install.
class DotnetRuntimeConan(ConanFile):
    name = "dotnet-runtime"
    description = ".NET is a free, cross-platform, open source developer platform."
    license = "MIT"
    homepage = "https://dotnet.microsoft.com"
    topics = ("dotnet", "coreclr", "runtime", "pre-built")
    package_type = "application"
    settings = "os", "arch", "compiler", "build_type"

    @property
    def _key(self):
        return f"{self.settings.os}-{self.settings.arch}"

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        # The same files whichever compiler or configuration consumes them.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def validate(self):
        if self._key not in self.conan_data["sources"][self.version]:
            raise ConanInvalidConfiguration(
                f"{self.ref} has no Microsoft build for {self._key}")

    def build(self):
        data = self.conan_data["sources"][self.version][self._key]
        archive = os.path.join(self.build_folder,
                               "runtime.zip" if data["url"].endswith(".zip") else "runtime.tar.gz")
        download(self, data["url"], archive)
        # Microsoft publishes SHA-512, which download() does not check.
        digest = hashlib.sha512()
        with open(archive, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                digest.update(block)
        if digest.hexdigest() != data["sha512"]:
            raise ConanException(f"{data['url']}: SHA-512 does not match")
        unzip(self, archive, destination=os.path.join(self.build_folder, "dotnet"))
        os.remove(archive)

    def package(self):
        built = os.path.join(self.build_folder, "dotnet")
        root = os.path.join(self.package_folder, "dotnet")
        # The dotnet launcher is for running apps from the command line; a
        # host that starts the runtime itself only needs hostfxr and the
        # shared framework.
        copy(self, "*", os.path.join(built, "host"), os.path.join(root, "host"))
        copy(self, "*", os.path.join(built, "shared"), os.path.join(root, "shared"))
        for name in ("LICENSE.txt", "ThirdPartyNotices.txt"):
            copy(self, name, built, os.path.join(self.package_folder, "licenses"))

        save(self, os.path.join(self.package_folder, self._cmake_module), textwrap.dedent(f"""\
            # A dotnet root, to carry as it is.
            get_filename_component(DOTNET_RUNTIME_ROOT "${{CMAKE_CURRENT_LIST_DIR}}/../../dotnet" ABSOLUTE)
            get_filename_component(DOTNET_RUNTIME_LICENSES "${{CMAKE_CURRENT_LIST_DIR}}/../../licenses" ABSOLUTE)
            set(DOTNET_RUNTIME_VERSION "{self.version}")
            """))

    @property
    def _cmake_module(self):
        return os.path.join("lib", "cmake", "dotnet-runtime-root.cmake")

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.bindirs = []
        self.cpp_info.set_property("cmake_file_name", "dotnet-runtime")
        self.cpp_info.set_property("cmake_target_name", "dotnet-runtime::dotnet-runtime")
        self.cpp_info.set_property("cmake_build_modules", [self._cmake_module])
