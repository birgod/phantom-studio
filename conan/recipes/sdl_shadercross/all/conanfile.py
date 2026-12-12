from conan import ConanFile
from conan.errors import ConanException
from conan.tools.apple import is_apple_os
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get, rmdir, save
import os

required_conan_version = ">=2.4"


class SDLShadercrossConan(ConanFile):
    name = "sdl_shadercross"
    description = "The shadercross tool: HLSL to SPIR-V, DXIL and MSL for SDL's GPU API"
    license = "Zlib"
    homepage = "https://github.com/libsdl-org/SDL_shadercross"
    topics = ("sdl", "sdl3", "gpu", "shader", "hlsl", "spirv", "dxil", "msl")
    package_type = "application"
    settings = "os", "arch", "compiler", "build_type"
    default_options = {
        "directx-shader-compiler/*:with_tools": False,
        "spirv-cross/*:build_executable": False,
        # The tool reads and writes files: SDL's subsystems would only pull in
        # the window system and the audio stack.
        **{f"sdl/*:{subsystem}": False for subsystem in (
            "audio", "video", "gpu", "render", "camera", "joystick", "haptic",
            "hidapi", "power", "sensor", "dialog", "tray")},
    }

    def configure(self):
        if self.settings.os == "Linux":
            self.options["sdl"].dbus = False
            self.options["sdl"].libudev = False

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        self.requires("sdl/3.4.22")
        self.requires("spirv-cross/1.4.357.0")
        self.requires("directx-shader-compiler/1.10.2611")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)
        rmdir(self, os.path.join(self.source_folder, "external"))

    @property
    def _dxc_libdir(self):
        return "bin" if self.settings.os == "Windows" else "lib"

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["SDLSHADERCROSS_DXC"] = True
        tc.cache_variables["SDLSHADERCROSS_SHARED"] = False
        tc.cache_variables["SDLSHADERCROSS_STATIC"] = True
        tc.cache_variables["SDLSHADERCROSS_SPIRVCROSS_SHARED"] = False
        tc.cache_variables["SDLSHADERCROSS_VENDORED"] = False
        tc.cache_variables["SDLSHADERCROSS_CLI"] = True
        tc.cache_variables["SDLSHADERCROSS_INSTALL"] = False
        tc.cache_variables["SDLSHADERCROSS_TESTS"] = False
        # Before spirv_cross_c, the build looks for each SPIRV-Cross library on
        # its own, quietly: CMakeDeps writes only spirv_cross_c, which brings
        # them all, so these find the system's (Homebrew's) instead, and two
        # SPIRV-Cross versions link into the tool, which then crashes.
        for lib in ("core", "glsl", "hlsl", "msl", "cpp", "reflect"):
            tc.cache_variables[f"CMAKE_DISABLE_FIND_PACKAGE_spirv_cross_{lib}"] = True
        # FindDirectXShaderCompiler looks in a vendored binaries' folder and
        # then the system: a dxc installed there would win over the package.
        dxc = self.dependencies["directx-shader-compiler"].package_folder
        found = {"INCLUDE_PATH": os.path.join(dxc, "include", "dxc")}
        if self.settings.os == "Windows":
            found["dxcompiler_BINARY"] = os.path.join(dxc, "bin", "dxcompiler.dll")
            found["dxcompiler_LIBRARY"] = os.path.join(dxc, "lib", "dxcompiler.lib")
            found["dxil_BINARY"] = os.path.join(dxc, "bin", "dxil.dll")
        else:
            suffix = ".dylib" if is_apple_os(self) else ".so"
            found["dxcompiler_LIBRARY"] = os.path.join(dxc, "lib", f"libdxcompiler{suffix}")
            found["dxil_LIBRARY"] = os.path.join(dxc, "lib", f"libdxil{suffix}")
        for name, path in found.items():
            # The find module takes a set variable as found, existing or not.
            if not os.path.exists(path):
                raise ConanException(f"directx-shader-compiler has no {path}")
            tc.cache_variables[f"DirectXShaderCompiler_{name}"] = path.replace("\\", "/")
        # DXC's libraries are packaged beside the tool: a path into the Conan
        # cache breaks once the package is restored into another cache.
        if self.settings.os != "Windows":
            origin = "@loader_path" if is_apple_os(self) else "$ORIGIN"
            # In the toolchain, not the cache: on the command line $ORIGIN
            # expands to nothing, and the tool loads the system's DXC.
            tc.variables["CMAKE_BUILD_WITH_INSTALL_RPATH"] = True
            tc.variables["CMAKE_INSTALL_RPATH"] = f"{origin}/../lib"
        tc.generate()
        deps = CMakeDeps(self)
        deps.set_property("spirv-cross", "cmake_file_name", "spirv_cross_c")
        deps.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build(target="shadercross")

    def package(self):
        copy(self, "LICENSE.txt", self.source_folder, os.path.join(self.package_folder, "licenses"))
        dxc = self.dependencies["directx-shader-compiler"]
        copy(self, "LICENSE.TXT", os.path.join(dxc.package_folder, "licenses"),
             os.path.join(self.package_folder, "licenses", "directx-shader-compiler"))
        bindir = os.path.join(self.package_folder, "bin")
        # The pattern matches the whole relative path: the build folder, or
        # Release/ under a multi-config generator (Visual Studio's).
        for pattern in ("shadercross", "*/shadercross", "shadercross.exe", "*/shadercross.exe"):
            copy(self, pattern, self.build_folder, bindir, keep_path=False)
        # Not dxil: dxcompiler signs with its own validator, and dxil is only
        # what the find module asks for at configure.
        for pattern in ("dxcompiler.dll", "libdxcompiler.*"):
            copy(self, pattern, os.path.join(dxc.package_folder, self._dxc_libdir),
                 os.path.join(self.package_folder, self._dxc_libdir), keep_path=False)
        # The target a consumer runs: IMPORTED GLOBAL so a plugin's directory sees it too.
        save(self, os.path.join(self.package_folder, "cmake", "shadercross-tool.cmake"),
             "if(NOT TARGET shadercross::shadercross)\n"
             "    add_executable(shadercross::shadercross IMPORTED GLOBAL)\n"
             "    set_target_properties(shadercross::shadercross PROPERTIES IMPORTED_LOCATION\n"
             '        "${CMAKE_CURRENT_LIST_DIR}/../bin/shadercross${CMAKE_EXECUTABLE_SUFFIX}")\n'
             "endif()\n")

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.set_property("cmake_file_name", "shadercross")
        self.cpp_info.set_property("cmake_build_modules", [os.path.join("cmake", "shadercross-tool.cmake")])
        self.cpp_info.builddirs = ["cmake"]
