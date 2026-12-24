import os

from conan import ConanFile
from conan.tools.apple import is_apple_os
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import collect_libs, copy, get, rm, rmdir

required_conan_version = ">=2.1"


# conan-center's recipe builds all of OCCT: its viewer and its Tcl test harness
# as well, with Tcl/Tk, FreeType, fontconfig, X11 and OpenGL behind them. What
# is wanted here is a STEP file read and turned into triangles, so this one
# builds the two toolkits that do it and those they link, and needs nothing but
# the system. (XCAF, which holds a file's names, colours and assembly, links
# OCCT's viewer toolkits; they build without a window system or fonts.)
#
# LGPL, so it is shared only.
class OpenCascadeConan(ConanFile):
    name = "opencascade"
    description = "Open CASCADE Technology: reading STEP files and meshing their shapes"
    topics = ("occt", "cad", "step", "brep")
    homepage = "https://dev.opencascade.org"
    license = "LGPL-2.1-only WITH OCCT-exception-1.0"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "shared-library"

    # The rest follows from what these link.
    _toolkits = ("TKDESTEP", "TKMesh")

    def validate(self):
        check_min_cppstd(self, 17)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        cppstd = str(self.settings.compiler.cppstd).replace("gnu", "")
        tc.cache_variables["BUILD_CPP_STANDARD"] = f"C++{cppstd}"
        tc.cache_variables["BUILD_LIBRARY_TYPE"] = "Shared"
        for module in ("FoundationClasses", "ModelingData", "ModelingAlgorithms",
                       "Visualization", "ApplicationFramework", "DataExchange", "Draw"):
            tc.cache_variables[f"BUILD_MODULE_{module}"] = False
        tc.cache_variables["BUILD_ADDITIONAL_TOOLKITS"] = ";".join(self._toolkits)
        for feature in ("FREETYPE", "TK", "OPENGL", "XLIB", "D3D", "FREEIMAGE", "FFMPEG",
                        "OPENVR", "RAPIDJSON", "DRACO", "TBB"):
            tc.cache_variables[f"USE_{feature}"] = False
        tc.cache_variables["BUILD_DOC_Overview"] = False
        tc.cache_variables["BUILD_RESOURCES"] = False
        tc.cache_variables["BUILD_USE_PCH"] = False
        tc.cache_variables["INSTALL_TEST_CASES"] = False
        tc.cache_variables["INSTALL_DIR_LAYOUT"] = "Unix"
        tc.cache_variables["INSTALL_DIR_BIN"] = "bin"
        tc.cache_variables["INSTALL_DIR_LIB"] = "lib"
        tc.cache_variables["INSTALL_DIR_INCLUDE"] = "include"
        # The toolkits are shipped as one folder, where each finds the others.
        # Through the toolchain file, not cache_variables: those reach CMake on
        # a command line, where $ORIGIN is a shell variable and arrives empty.
        tc.variables["CMAKE_INSTALL_RPATH"] = "@loader_path" if is_apple_os(self) else "$ORIGIN"
        if is_apple_os(self):
            tc.cache_variables["INSTALL_NAME_DIR"] = "@rpath"
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        cmake = CMake(self)
        cmake.install()
        for licence in ("LICENSE_LGPL_21.txt", "OCCT_LGPL_EXCEPTION.txt"):
            copy(self, licence, src=self.source_folder,
                 dst=os.path.join(self.package_folder, "licenses"))
        # A debug build installs into folders of its own.
        for suffix in ("d", "i"):
            for folder in ("bin", "lib"):
                copy(self, "*", src=os.path.join(self.package_folder, folder + suffix),
                     dst=os.path.join(self.package_folder, folder))
                rmdir(self, os.path.join(self.package_folder, folder + suffix))
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        for script in ("*.sh", "*.bat"):
            rm(self, script, self.package_folder, recursive=True)
        rm(self, "*.pdb", self.package_folder, recursive=True)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "OpenCASCADE")
        self.cpp_info.set_property("cmake_target_name", "OpenCASCADE::OpenCASCADE")
        self.cpp_info.libs = collect_libs(self)
