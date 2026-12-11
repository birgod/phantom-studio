from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomSQLiteConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("sqlite3/3.55.0")

    def configure(self):
        sqlite = self.options["sqlite3"]
        # Taken into the module: nothing to ship beside it.
        sqlite.shared = False
        # Full-text search, which a project's own tables want more often than
        # not.
        sqlite.enable_fts5 = True

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
