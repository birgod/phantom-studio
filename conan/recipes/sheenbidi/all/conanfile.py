import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Not on conan-center. Its own CMakeLists asks for a C++ compiler for the tools
# and the tests; the one here builds the library alone.
class SheenBidiConan(ConanFile):
    name = "sheenbidi"
    description = "The Unicode Bidirectional Algorithm, and which script a text is in"
    topics = ("unicode", "bidi", "text", "script")
    homepage = "https://github.com/Tehreer/SheenBidi"
    license = "Apache-2.0"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "fPIC": [True, False],
    }
    default_options = {
        "fPIC": True,
    }
    # Small, and only the engine links it.
    package_type = "static-library"
    languages = "C"
    exports_sources = "CMakeLists.txt"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["SHEENBIDI_SRC_DIR"] = self.source_folder.replace("\\", "/")
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure(build_script_folder=self.export_sources_folder)
        cmake.build()

    def package(self):
        for file in ("LICENSE", "NOTICE"):
            copy(self, file, src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "sheenbidi")
        self.cpp_info.set_property("cmake_target_name", "sheenbidi::sheenbidi")
        self.cpp_info.libs = ["SheenBidi"]
