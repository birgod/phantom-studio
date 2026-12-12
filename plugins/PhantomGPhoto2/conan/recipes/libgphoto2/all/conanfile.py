import glob
import os
import re
import shutil
import textwrap
from io import StringIO

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.apple import fix_apple_shared_install_name, is_apple_os
from conan.tools.build import cross_building
from conan.tools.env import Environment, VirtualBuildEnv, VirtualRunEnv
from conan.tools.files import copy, get, mkdir, rm, rmdir, save
from conan.tools.gnu import Autotools, AutotoolsDeps, AutotoolsToolchain, PkgConfigDeps
from conan.tools.layout import basic_layout
from conan.tools.microsoft import is_msvc

required_conan_version = ">=2.1"


# conan-center's recipe (2.5.33) brought up to the release that fixes the CVEs in
# ptp2, with three things of its own:
#
#   - Only the camera drivers a modern camera uses. The default set is about sixty
#     drivers for old webcams and keychain cameras, and each is dlopened on every
#     detection. ptp2 is every Canon, Nikon, Sony, Fuji, Panasonic and Pentax body
#     since around 2000; canon is the older EOS and PowerShot that do not speak PTP.
#   - The drivers and port libraries are not under lib/<name>/<version>, a path
#     compiled in, but in folders a consumer ships and points CAMLIBS / IOLIBS at.
#   - The vusb port library (a virtual Nikon D750) is built and kept apart, so a
#     test can go through the real library with no camera, and a product never
#     lists a camera that is not there.
#
# LGPL: shared only. libltdl is absorbed; that replaces nothing a user could not
# still replace, since it goes with the library.
class LibGphoto2Conan(ConanFile):
    name = "libgphoto2"
    url = "https://github.com/conan-io/conan-center-index"
    description = "The libgphoto2 camera access and control library."
    homepage = "http://www.gphoto.org/"
    license = "LGPL-2.1"
    topics = ("gphoto2", "libgphoto2", "libgphoto", "photo")
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"camlibs": ["ANY"]}
    default_options = {"camlibs": "ptp2,canon", "libtool/*:shared": False}

    def configure(self):
        self.settings.rm_safe("compiler.cppstd")
        self.settings.rm_safe("compiler.libcxx")

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires("libtool/2.4.7")
        self.requires("libusb/1.0.30")

    def validate(self):
        if is_msvc(self):
            raise ConanInvalidConfiguration("libgphoto2 does not build with MSVC")

    def build_requirements(self):
        if not self.conf.get("tools.gnu:pkg_config", check_type=str):
            self.tool_requires("pkgconf/[>=2.2 <3]")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        VirtualBuildEnv(self).generate()
        if not cross_building(self):
            VirtualRunEnv(self).generate(scope="build")

        tc = AutotoolsToolchain(self)
        tc.configure_args.extend([
            f"--with-camlibs={self.options.camlibs}",
            # The raw decoders and their exif for old PowerShots; Olympus' XML
            # dialect; the Lumix Wi-Fi driver. None of what this is for.
            "--with-libexif=no",
            "--with-libxml-2.0=no",
            "--with-libcurl=no",
            "--without-jpeg",
            "--disable-nls",
            # libusb 1.0 only, by pkg-config.
            "--with-libusb=no",
            "--disable-serial",
            "--enable-vusb",
            "--datadir=${prefix}/res",
            "udevscriptdir=${prefix}/res",
            "utilsdir=${prefix}/bin",
        ])
        if is_apple_os(self):
            # Room for _fix_apple_loadable to rename what the modules link; by
            # -Wl, or libtool drops it.
            tc.extra_ldflags.append("-Wl,-headerpad_max_install_names")
        tc.generate()
        AutotoolsDeps(self).generate()
        PkgConfigDeps(self).generate()

    def _drop_rpath(self):
        """⚠️ conan's --prefix=/ makes libtool burn RUNPATH //lib into everything,
        which finds the system's libusb and libgphoto2 before the shipped ones."""
        for script in ("libtool", os.path.join("libgphoto2_port", "libtool")):
            path = os.path.join(self.build_folder, script)
            with open(path) as f:
                text = f.read()
            text = re.sub(r'^hardcode_libdir_flag_spec=.*$', 'hardcode_libdir_flag_spec=""',
                          text, flags=re.M)
            text = re.sub(r'^runpath_var=.*$', 'runpath_var=DIE_RPATH_DIE', text, flags=re.M)
            with open(path, "w") as f:
                f.write(text)

    def build(self):
        autotools = Autotools(self)
        autotools.configure()
        self._drop_rpath()
        autotools.make()

    def _collect_loadable(self):
        """Move what the libraries dlopen out of the versioned folders."""
        pkg = self.package_folder
        camlibs = os.path.join(pkg, "camlibs")
        iolibs = os.path.join(pkg, "iolibs")
        virtual = os.path.join(pkg, "iolibs-virtual")
        for folder in (camlibs, iolibs, virtual):
            mkdir(self, folder)
        # .so on macOS too: libtool names a loadable module so there, keeping
        # .dylib for the libraries that are linked.
        for path in glob.glob(os.path.join(pkg, "lib", "libgphoto2", "*", "*.so")):
            shutil.move(path, camlibs)
        for path in glob.glob(os.path.join(pkg, "lib", "libgphoto2_port", "*", "*.so")):
            name = os.path.basename(path)
            if name.startswith("vusb"):
                shutil.move(path, virtual)
            elif name.startswith(("usb1", "ptpip")):
                shutil.move(path, iolibs)
        rmdir(self, os.path.join(pkg, "lib", "libgphoto2"))
        rmdir(self, os.path.join(pkg, "lib", "libgphoto2_port"))

    def _fix_apple_loadable(self):
        """⚠️ macOS: the modules link libgphoto2 by the path --prefix=/ installed
        it at (/lib/libgphoto2.6.dylib), on no Mac, and fix_apple_shared_install_name
        only sees lib/. By @rpath instead, found beside them in either place they
        live: the package (../lib) and a plugin bundle (.., the module's folder)."""
        if not is_apple_os(self):
            return
        pkg = self.package_folder
        for folder in ("camlibs", "iolibs", "iolibs-virtual"):
            for path in glob.glob(os.path.join(pkg, folder, "*.so")):
                out = StringIO()
                self.run(f'otool -L "{path}"', stdout=out)
                changes = [f'-change "{dep}" "@rpath/{os.path.basename(dep)}"'
                           for dep in re.findall(r"^\s+(/lib/\S+)", out.getvalue(), re.M)]
                self.run(f'install_name_tool {" ".join(changes)} '
                         f'-add_rpath @loader_path/../lib -add_rpath @loader_path/.. "{path}"')
                # The edit voids the linker's signature, and arm64 runs nothing unsigned.
                self.run(f'codesign --force --sign - "{path}"')

    def _write_udev_rules(self):
        """The tool that writes them is built here and asks the drivers built here.

        Since udev 201 the rules only say "look it up", and the cameras are in the
        hwdb: a rules file alone gives no access to anything.
        """
        if self.settings.os != "Linux" or cross_building(self):
            return
        pkg = self.package_folder
        env = Environment()
        env.define("CAMLIBS", os.path.join(pkg, "camlibs"))
        env.define("IOLIBS", os.path.join(pkg, "iolibs"))
        env.prepend_path("LD_LIBRARY_PATH", os.path.join(pkg, "lib"))
        rules = os.path.join(pkg, "res", "70-libgphoto2.rules")
        hwdb = os.path.join(pkg, "res", "20-libgphoto2.hwdb")
        tool = os.path.join(pkg, "bin", "print-camera-list")
        with env.vars(self).apply():
            self.run(f'"{tool}" udev-rules version 201 > "{rules}"')
            self.run(f'"{tool}" hwdb > "{hwdb}"')

    def package(self):
        copy(self, "COPYING", src=self.source_folder, dst=os.path.join(self.package_folder, "licenses"))
        Autotools(self).install()
        rm(self, "*.la", os.path.join(self.package_folder, "lib"), recursive=True)
        self._collect_loadable()
        self._fix_apple_loadable()
        fix_apple_shared_install_name(self)
        self._write_udev_rules()
        rmdir(self, os.path.join(self.package_folder, "bin"))
        rmdir(self, os.path.join(self.package_folder, "lib", "udev"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))
        rmdir(self, os.path.join(self.package_folder, "share"))
        rmdir(self, os.path.join(self.package_folder, "res", "doc"))
        rm(self, "check-ptp-camera", os.path.join(self.package_folder, "res"))
        rmdir(self, os.path.join(self.package_folder, "res", "libgphoto2"))
        rmdir(self, os.path.join(self.package_folder, "res", "libgphoto2_port"))
        save(self, os.path.join(self.package_folder, "lib", "cmake", "libgphoto2-loadable.cmake"),
             textwrap.dedent("""\
                # What libgphoto2 opens itself at run time. Nothing links these;
                # they are shipped, and CAMLIBS / IOLIBS name where.
                get_filename_component(_gp_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
                set(LIBGPHOTO2_CAMLIBS_DIR "${_gp_root}/camlibs")
                set(LIBGPHOTO2_IOLIBS_DIR "${_gp_root}/iolibs")
                set(LIBGPHOTO2_VIRTUAL_IOLIBS_DIR "${_gp_root}/iolibs-virtual")
                set(LIBGPHOTO2_UDEV_RULES
                    "${_gp_root}/res/70-libgphoto2.rules"
                    "${_gp_root}/res/20-libgphoto2.hwdb")
                unset(_gp_root)
            """))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "libgphoto2")
        self.cpp_info.set_property("cmake_target_name", "libgphoto2::libgphoto2")
        self.cpp_info.set_property("cmake_build_modules",
                                   [os.path.join("lib", "cmake", "libgphoto2-loadable.cmake")])
        self.cpp_info.builddirs = [os.path.join("lib", "cmake")]
        self.cpp_info.libs = ["gphoto2", "gphoto2_port"]
        self.cpp_info.resdirs = ["res"]
        if self.settings.os in ("FreeBSD", "Linux"):
            self.cpp_info.system_libs = ["dl", "m"]
