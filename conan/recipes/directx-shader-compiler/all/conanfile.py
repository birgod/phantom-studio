from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd, cross_building
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get
from conan.tools.scm import Version
import os


required_conan_version = ">=2.1"


class DirectXShaderCompilerConan(ConanFile):
    name = "directx-shader-compiler"
    description = "Compiler and library for translating HLSL shaders to DXIL and SPIR-V"
    license = "NCSA"
    url = "https://github.com/conan-io/conan-center-index"
    homepage = "https://github.com/microsoft/DirectXShaderCompiler"
    topics = ("hlsl", "dxil", "spirv", "shaders")
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "with_spirv": [True, False],
        "with_tools": [True, False],
    }
    default_options = {
        "with_spirv": True,
        "with_tools": True,
    }
    short_paths = True

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        if self.settings.os != "Windows":
            self.requires("directx-headers/1.619.1", headers=True, libs=False, run=False)
        if self.options.with_spirv:
            self.requires("spirv-headers/1.4.357.0")
            self.requires("spirv-tools/1.4.357.0")

    def validate(self):
        check_min_cppstd(self, 17)
        if self.settings.os not in ("Windows", "Linux", "Macos"):
            raise ConanInvalidConfiguration("This recipe supports Windows, Linux and macOS")
        if self.settings.os == "Windows" and self.settings.compiler != "msvc":
            raise ConanInvalidConfiguration("DXC requires MSVC on Windows")
        if self.options.with_spirv and self.dependencies["spirv-tools"].options.shared:
            raise ConanInvalidConfiguration("DXC needs spirv-tools/*:shared=False for SPIRV-Tools-opt")

    def validate_build(self):
        if cross_building(self):
            raise ConanInvalidConfiguration("Cross-building DXC requires native LLVM TableGen tools")

    def build_requirements(self):
        # CMake 3 has no generator for Visual Studio 2026 (msvc 195). Others
        # keep CMake 3, which DXC is known to build with.
        if self.settings.os == "Windows" and Version(str(self.settings.compiler.version)) >= "195":
            self.tool_requires("cmake/[>=4 <5]")
        else:
            self.tool_requires("cmake/[>=3.17.2 <4]")

    def _windows_sdk_include_dir(self):
        # FindD3D12 reads KitsRoot10 from the 64-bit registry view, which can
        # name a kit without the headers (C:\Program Files\Windows Kits\10 with
        # only the debuggers and test tools). Look in both views and the usual place,
        # for the asked-for SDK version or else the newest that has d3d12.h.
        roots = []
        try:
            import winreg
            for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):
                try:
                    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                        r"SOFTWARE\Microsoft\Windows Kits\Installed Roots",
                                        0, winreg.KEY_READ | view) as key:
                        roots.append(winreg.QueryValueEx(key, "KitsRoot10")[0])
                except OSError:
                    pass
        except ImportError:
            pass
        roots.append(os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                                  "Windows Kits", "10"))
        wanted = self.conf.get("tools.microsoft:winsdk_version")
        for root in roots:
            include = os.path.join(root, "Include")
            if not os.path.isdir(include):
                continue
            versions = sorted((v for v in os.listdir(include) if v.startswith("10.")),
                              key=lambda v: Version(v), reverse=True)
            if wanted:
                versions = [v for v in versions if v.startswith(wanted)] + versions
            for version in versions:
                candidate = os.path.join(include, version)
                if (os.path.isfile(os.path.join(candidate, "um", "d3d12.h")) and
                        os.path.isfile(os.path.join(candidate, "shared", "dxgi1_4.h"))):
                    return candidate
        return None

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.variables["BUILD_SHARED_LIBS"] = False
        tc.variables["CMAKE_POSITION_INDEPENDENT_CODE"] = True
        tc.variables["LLVM_TARGETS_TO_BUILD"] = "None"
        tc.variables["LLVM_DEFAULT_TARGET_TRIPLE"] = "dxil-ms-dx"
        tc.variables["LLVM_ENABLE_EH"] = True
        tc.variables["LLVM_ENABLE_RTTI"] = True
        tc.variables["LLVM_ENABLE_TERMINFO"] = False
        tc.variables["LLVM_ENABLE_ZLIB"] = False
        tc.variables["LLVM_INCLUDE_TESTS"] = False
        tc.variables["LLVM_INCLUDE_DOCS"] = False
        tc.variables["LLVM_INCLUDE_EXAMPLES"] = False
        tc.variables["LLVM_INCLUDE_UTILS"] = False
        tc.variables["LLVM_OPTIMIZED_TABLEGEN"] = False
        tc.variables["LIBCLANG_BUILD_STATIC"] = True
        tc.variables["CLANG_BUILD_EXAMPLES"] = False
        tc.variables["CLANG_ENABLE_ARCMT"] = False
        tc.variables["CLANG_ENABLE_STATIC_ANALYZER"] = False
        tc.variables["HLSL_INCLUDE_TESTS"] = False
        tc.variables["HLSL_BUILD_DXILCONV"] = False
        tc.variables["HLSL_ENABLE_FIXED_VER"] = True
        # Use the generated sources in the tree: regenerating them checks the
        # result against whatever clang-format the machine has, and fails on another version.
        tc.variables["HLSL_DISABLE_SOURCE_GENERATION"] = True
        tc.variables["HLSL_SUPPORT_QUERY_GIT_COMMIT_INFO"] = False
        # Match the normal MSVC STL ABI used by the Conan SPIRV-Tools package.
        tc.variables["HLSL_ENABLE_DEBUG_ITERATORS"] = True
        tc.variables["ENABLE_SPIRV_CODEGEN"] = self.options.with_spirv
        tc.variables["SPIRV_BUILD_TESTS"] = False
        # Forward slashes: a Windows path in the toolchain reads as escapes
        # ("\U"), and CMake stops at a syntax error.
        def include_dir(name):
            return self.dependencies[name].cpp_info.includedirs[0].replace("\\", "/")

        if self.settings.os != "Windows":
            tc.variables["DIRECTX_HEADER_INCLUDE_DIR"] = include_dir("directx-headers")
        else:
            sdk = self._windows_sdk_include_dir()
            if sdk:
                # Found already, so FindD3D12 keeps these.
                tc.cache_variables["D3D12_INCLUDE_DIR"] = os.path.join(sdk, "um").replace("\\", "/")
                tc.cache_variables["DXGI_INCLUDE_DIR"] = os.path.join(sdk, "shared").replace("\\", "/")
        if self.options.with_spirv:
            tc.variables["SPIRV_HEADER_INCLUDE_DIR"] = include_dir("spirv-headers")
            # LLVM links a static library's LINK_LIBS as INTERFACE only, so
            # clangSPIRV gets no include path from SPIRV-Tools-opt: the patched
            # external/ no longer sets this as the vendored build did.
            tc.variables["SPIRV_TOOLS_INCLUDE_DIR"] = include_dir("spirv-tools")
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        # dxil is the validator that signs DXIL; it installs with no component of its own.
        targets = ["dxcompiler", "dxildll"]
        if self.options.with_tools:
            targets.append("dxc")
        cmake.build(target=targets)

    def package(self):
        for filename in ("LICENSE.TXT", "ThirdPartyNotices.txt"):
            copy(self, filename, self.source_folder, os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install(component="dxcompiler")
        cmake.install(component="dxc-headers")
        if self.options.with_tools:
            cmake.install(component="dxc")
        # The pattern matches the whole relative path: bin/, lib/, or a folder
        # deeper (bin/Release/) under a multi-config generator.
        if self.settings.os == "Windows":
            copy(self, "*/dxil.dll", self.build_folder, os.path.join(self.package_folder, "bin"), keep_path=False)
            copy(self, "*/dxil.lib", self.build_folder, os.path.join(self.package_folder, "lib"), keep_path=False)
        else:
            copy(self, "*/libdxil.*", self.build_folder, os.path.join(self.package_folder, "lib"), keep_path=False)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "directx-shader-compiler")
        self.cpp_info.set_property("cmake_target_name", "directx-shader-compiler::dxcompiler")
        self.cpp_info.libs = ["dxcompiler"]
        if self.settings.os == "Linux":
            self.cpp_info.system_libs = ["dl", "m", "pthread"]
        if self.options.with_tools:
            self.buildenv_info.prepend_path("PATH", os.path.join(self.package_folder, "bin"))
        else:
            self.cpp_info.bindirs = ["bin"] if self.settings.os == "Windows" else []
