from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomAlembicConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("alembic/1.8.8")

    def generate(self):
        CMakeDeps(self).generate()
