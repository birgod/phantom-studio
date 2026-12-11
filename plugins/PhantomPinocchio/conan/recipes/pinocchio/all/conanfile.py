import os
import re

from conan import ConanFile
from conan.tools.files import copy, get, load, save
from conan.tools.layout import basic_layout

required_conan_version = ">=2"


class PinocchioConan(ConanFile):
    # Pinocchio's headers alone. conan-center's recipe builds the shared
    # libraries and requires urdfdom (which does not build with GCC 16, and
    # which nothing here needs: the models come from the engine). The
    # algorithms are templates, used here without the explicit instantiation
    # library; Boost is needed for its headers only.
    name = "pinocchio"
    package_type = "header-library"
    license = "BSD-2-Clause"
    homepage = "https://stack-of-tasks.github.io/pinocchio/"
    url = "https://github.com/stack-of-tasks/pinocchio"
    description = (
        "Rigid body dynamics algorithms and their analytical derivatives "
        "(headers only)"
    )
    topics = ("robotics", "kinematics", "dynamics", "rigid-body-dynamics")
    settings = "os", "compiler", "build_type", "arch"
    no_copy_source = True

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires("eigen/5.0.1", transitive_headers=True)
        self.requires("boost/[>=1.84.0 <1.90.0]", transitive_headers=True)

    def configure(self):
        self.options["boost"].header_only = True

    def package_id(self):
        self.info.clear()

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def build(self):
        # The three headers its CMake (jrl-cmakemodules) would write.
        major, minor, patch = str(self.version).split(".")
        values = {
            "LIBRARY_NAME": "PINOCCHIO",
            "PACKAGE_CPPNAME": "PINOCCHIO",
            "EXPORT_SYMBOL": "pinocchio_EXPORTS",
            "PROJECT_VERSION": str(self.version),
            "PROJECT_VERSION_MAJOR_CONFIG": major,
            "PROJECT_VERSION_MINOR_CONFIG": minor,
            "PROJECT_VERSION_PATCH_CONFIG": patch,
        }
        templates = os.path.join(self.source_folder, "cmake")
        out = os.path.join(self.build_folder, "include", "pinocchio")
        for template, header in (
            ("config.hh.cmake", "config.hpp"),
            ("deprecated.hh.cmake", "deprecated.hpp"),
            ("warning.hh.cmake", "warning.hpp"),
        ):
            text = load(self, os.path.join(templates, template))
            text = re.sub(r"@([A-Za-z_]+)@", lambda m: values[m.group(1)], text)
            save(self, os.path.join(out, header), text)

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*", src=os.path.join(self.source_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))
        copy(self, "*.hpp", src=os.path.join(self.build_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.requires = ["eigen::eigen", "boost::headers"]
        self.cpp_info.defines = ["PINOCCHIO_STATIC"]
        if self.settings.os == "Windows":
            # Its headers call min and max, which windows.h (brought in ahead
            # of them) makes macros of.
            self.cpp_info.defines.append("NOMINMAX")
            # Pinocchio's headers bring in Boost.Serialization's, which on
            # Windows name its compiled libraries to the linker and mark some
            # of their members dllexport (codecvt_null<wchar_t>'s constructor,
            # whose closure MSVC then emits wherever it is seen). Boost is
            # headers only here: neither has anything to reach.
            self.cpp_info.defines += ["BOOST_ALL_NO_LIB", "BOOST_SYMBOL_EXPORT="]
        self.cpp_info.set_property("cmake_file_name", "pinocchio")
        self.cpp_info.set_property("cmake_target_name", "pinocchio::pinocchio")
