import glob
import os
import re
import textwrap

from conan import ConanFile
from conan.tools.apple import is_apple_os
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get, rm, rmdir, save

required_conan_version = ">=2.1"


# Not on conan-center, and the conanfile in the project's own tree is for
# building from a checkout (scm revisions, gtest, PKCS#11 on by default).
#
# LGPL, so it is shared only. Its reader and card backends are opened by its own
# LibraryManager, which picks files by name ("...readers.so", "...cards.so");
# lib/cmake/logicalaccess-backends.cmake lists them for whoever ships them.
class LogicalAccessConan(ConanFile):
    name = "logicalaccess"
    description = "RFID and smart card reader library (PC/SC, USB and serial readers)"
    topics = ("rfid", "nfc", "pcsc", "smartcard", "mifare")
    homepage = "https://github.com/liblogicalaccess/liblogicalaccess"
    license = "LGPL-3.0-or-later"
    settings = "os", "arch", "compiler", "build_type"
    package_type = "shared-library"

    def configure(self):
        # One compiled Boost library is linked (llacommon uses Boost.Filesystem);
        # everything else is taken header-only. Building the rest would cost
        # far more than this library does.
        boost = self.options["boost"]
        boost.header_only = False
        for library in (
            "chrono", "cobalt", "context", "contract", "coroutine", "fiber",
            "graph", "graph_parallel", "iostreams", "json", "locale", "log",
            "math", "mpi", "nowide", "process", "program_options", "python",
            "random", "regex", "serialization", "stacktrace", "test", "thread",
            "timer", "type_erasure", "url", "wave",
        ):
            setattr(boost, "without_" + library, True)
        # On Windows the keyboard-reader hook is a small program that parses its
        # command line with Boost.ProgramOptions.
        if self.settings.os == "Windows":
            boost.without_program_options = False

    def requirements(self):
        self.requires("boost/1.88.0", transitive_headers=True)
        self.requires("openssl/3.5.4", transitive_headers=True)
        self.requires("nlohmann_json/3.12.0", transitive_headers=True)

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        # Upstream builds on Linux and Windows only: most of its POSIX code is
        # behind __linux__ or __unix__, neither of which clang defines on macOS.
        apply_conandata_patches(self)
        # Its settings find their own bundle through CoreFoundation on macOS,
        # which nothing links.
        save(self, os.path.join(self.source_folder, "plugins", "logicalaccess", "plugins",
                                "llacommon", "CMakeLists.txt"),
             "\nif(APPLE)\n"
             "    target_link_libraries(llacommon PRIVATE \"-framework CoreFoundation\")\n"
             "endif()\n", append=True)

    def generate(self):
        tc = CMakeToolchain(self)
        # Their CMakeLists adds its test tree unless this is exactly OFF.
        tc.cache_variables["BUILD_TESTING"] = "OFF"
        # PKCS#11 is a smart-card credential feature that pulls in cppkcs11.
        tc.cache_variables["LLA_BUILD_PKCS"] = False
        tc.cache_variables["LLA_BUILD_LIBUSB"] = False
        tc.cache_variables["LLA_BUILD_RFIDEAS"] = False
        tc.cache_variables["LIBLOGICALACCESS_VERSION_STRING"] = str(self.version)
        tc.cache_variables["LIBLOGICALACCESS_WINDOWS_VERSION"] = str(self.version).replace(".", ",") + ",0"
        tc.cache_variables["TARGET_ARCH"] = str(self.settings.arch)
        # The backends name each other in DT_NEEDED and are shipped as one
        # folder. Unversioned sonames make the file LibraryManager picks by name
        # the same file the others ask for, and $ORIGIN finds it beside them.
        tc.cache_variables["CMAKE_PLATFORM_NO_VERSIONED_SONAME"] = True
        # Through the toolchain file, not cache_variables: those reach CMake on a
        # command line, where $ORIGIN is a shell variable and arrives empty.
        if is_apple_os(self):
            tc.variables["CMAKE_INSTALL_RPATH"] = "@loader_path"
        else:
            tc.variables["CMAKE_INSTALL_RPATH"] = "$ORIGIN"
        tc.generate()
        CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        cmake = CMake(self)
        cmake.install()
        # The samples are installed beside the libraries.
        rm(self, "basic*", os.path.join(self.package_folder, "bin"))
        if not os.listdir(os.path.join(self.package_folder, "bin")):
            rmdir(self, os.path.join(self.package_folder, "bin"))
        rm(self, "*.pdb", self.package_folder, recursive=True)
        save(self, os.path.join(self.package_folder, "lib", "cmake", "logicalaccess-backends.cmake"),
             textwrap.dedent("""\
                # The reader and card backends liblogicalaccess opens itself at
                # run time. Nothing links them; they have to be shipped beside
                # the libraries that are linked.
                get_filename_component(_lla_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
                if(WIN32)
                    set(_lla_dir "${_lla_root}/bin")
                else()
                    set(_lla_dir "${_lla_root}/lib")
                endif()
                file(GLOB LOGICALACCESS_BACKENDS
                    "${_lla_dir}/*readers${CMAKE_SHARED_LIBRARY_SUFFIX}"
                    "${_lla_dir}/*cards${CMAKE_SHARED_LIBRARY_SUFFIX}"
                    "${_lla_dir}/*unified${CMAKE_SHARED_LIBRARY_SUFFIX}")
                unset(_lla_dir)
                unset(_lla_root)
            """))

    def _backends(self):
        if self.settings.os == "Windows":
            files = glob.glob(os.path.join(self.package_folder, "lib", "*.lib"))
        else:
            files = glob.glob(os.path.join(self.package_folder, "lib", "*.so")) + \
                glob.glob(os.path.join(self.package_folder, "lib", "*.dylib"))
        names = []
        for f in files:
            name = re.sub(r"^lib", "", os.path.basename(f))
            name = re.sub(r"\.(so|dylib|lib)$", "", name)
            if re.search(r"(readers|cards|unified)$", name):
                names.append(name)
        return sorted(names)

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "logicalaccess")
        self.cpp_info.set_property("cmake_target_name", "logicalaccess::logicalaccess")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("lib", "cmake", "logicalaccess-backends.cmake")])
        self.cpp_info.builddirs = [os.path.join("lib", "cmake")]

        core = self.cpp_info.components["core"]
        core.set_property("cmake_target_name", "logicalaccess::core")
        core.libs = ["logicalaccess", "logicalaccess-cryptolib", "llacommon"]
        core.requires = ["boost::headers", "boost::filesystem", "openssl::crypto",
                         "openssl::ssl", "nlohmann_json::nlohmann_json"]
        if self.settings.os in ("Linux", "FreeBSD"):
            core.system_libs = ["dl", "pthread"]

        # A backend is linked only when a consumer needs its types (a reader
        # that resolves a card's commands with dynamic_pointer_cast needs that
        # card's typeinfo); otherwise it is opened at run time.
        for name in self._backends():
            backend = self.cpp_info.components[name]
            backend.set_property("cmake_target_name", f"logicalaccess::{name}")
            backend.libs = [name]
            backend.requires = ["core"]
