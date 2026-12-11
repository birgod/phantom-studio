from conan import ConanFile
from conan.tools.files import copy, get
from conan.tools.layout import basic_layout
import os

required_conan_version = ">=2.1"


class DirectXHeadersConan(ConanFile):
    name = "directx-headers"
    description = "Headers for using D3D12"
    license = "MIT"
    homepage = "https://github.com/microsoft/DirectX-Headers"
    topics = ("3d", "d3d", "d3d12", "direct", "direct3d", "directx", "graphics")
    # Only the headers: DXC is all that requires them, on Linux and macOS, and
    # it reads them through its WinAdapter. conancenter's recipe builds the
    # GUID libraries too and refuses macOS, where DXC needs the headers alike.
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def package_id(self):
        self.info.clear()

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def package(self):
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        copy(self, "*", os.path.join(self.source_folder, "include"),
             os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        if self.settings.os != "Windows":
            self.cpp_info.includedirs.append(os.path.join("include", "wsl", "stubs"))
        self.cpp_info.set_property("cmake_file_name", "DirectX-Headers")
        self.cpp_info.set_property("cmake_target_name", "Microsoft::DirectX-Headers")
        self.cpp_info.set_property("pkg_config_name", "DirectX-Headers")
