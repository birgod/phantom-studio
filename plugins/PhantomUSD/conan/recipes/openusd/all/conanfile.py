import os

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, rename, replace_in_file, rm, rmdir

required_conan_version = ">=2.1"


# conan-center's recipe stops at 26.08, which still reads the old crate files
# 26.11 refuses (GHSA-75r4-2rhh-hrxw), and makes some thirty libraries with
# Hydra, OpenSubdiv, OpenGL and X11 behind them. What is wanted here is a stage
# opened and read, so this one builds the scene description alone, as the single
# library upstream calls monolithic (usd_ms).
#
# It looks for its schemas in a folder named usd beside that library
# (lib/usd/plugInfo.json here): whoever ships the library ships the folder.
class OpenUSDConan(ConanFile):
    name = "openusd"
    description = "Universal Scene Description: composing and reading stages"
    topics = ("usd", "usdz", "scene", "3d")
    homepage = "https://openusd.org"
    license = "LicenseRef-TOST-1.0"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "shared-library"

    def requirements(self):
        # The TBB PhantomOpen3D's Open3D (0.20.0) carries. The two libraries
        # have one name, so a process holds the one that came first: TBB lets a
        # newer one stand in for an older, not the other way round.
        # Its headers call TBB inline, so whoever uses them links it too.
        self.requires("onetbb/2021.12.0", transitive_headers=True, transitive_libs=True,
                      options={"tbbmalloc": False, "tbbbind": False})

    def validate(self):
        check_min_cppstd(self, 17)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        # The one library is given lib/ under itself to look in, from a prefix
        # upstream leaves unset. A plugin ships it with TBB beside it.
        replace_in_file(self, os.path.join(self.source_folder, "cmake", "macros", "Private.cmake"),
                        'INSTALL_RPATH "${final}"',
                        'INSTALL_RPATH "${final};$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>"')

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["PXR_BUILD_MONOLITHIC"] = True
        tc.cache_variables["BUILD_SHARED_LIBS"] = True
        for part in ("TESTS", "EXAMPLES", "TUTORIALS", "USD_TOOLS", "IMAGING",
                     "USD_IMAGING", "USD_VALIDATION", "EXEC", "USDVIEW"):
            tc.cache_variables[f"PXR_BUILD_{part}"] = False
        for feature in ("PYTHON", "GL", "METAL", "VULKAN", "MATERIALX"):
            tc.cache_variables[f"PXR_ENABLE_{feature}_SUPPORT"] = False
        # Not PXR_PLUGINPATH_NAME: a machine set up for another USD application
        # names that one's plugins there, built against its library.
        tc.cache_variables["PXR_OVERRIDE_PLUGINPATH_NAME"] = "PHANTOM_USD_PLUGINPATH"
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        cmake = CMake(self)
        cmake.install()
        for licence in ("LICENSE.txt", "NOTICE.txt"):
            copy(self, licence, src=self.source_folder,
                 dst=os.path.join(self.package_folder, "licenses"))
        # The definition of UsdPreviewSurface and its nodes, the one plugin kept
        # apart from the schemas: with them, one folder is all there is to ship.
        plugins = os.path.join(self.package_folder, "plugin")
        rename(self, os.path.join(plugins, "usd", "usdShaders"),
               os.path.join(self.package_folder, "lib", "usd", "usdShaders"))
        rmdir(self, plugins)
        rm(self, "pxrConfig.cmake", self.package_folder)
        rmdir(self, os.path.join(self.package_folder, "cmake"))
        rm(self, "*.pdb", self.package_folder, recursive=True)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "OpenUSD")
        self.cpp_info.set_property("cmake_target_name", "OpenUSD::OpenUSD")
        self.cpp_info.libs = ["usd_ms"]
        self.cpp_info.requires = ["onetbb::libtbb"]
        # Windows: upstream installs the DLL with its import library.
        self.cpp_info.bindirs = ["lib"]
        self.cpp_info.resdirs = [os.path.join("lib", "usd")]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m", "pthread", "dl"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["ws2_32", "dbghelp", "shlwapi"]
