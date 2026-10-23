from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomLogicalAccessConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # liblogicalaccess is vendored as a submodule and built here, so its own
    # dependencies are declared in this plugin rather than at the root: the
    # engine carries no Boost and no OpenSSL, and never will.
    def requirements(self):
        self.requires("boost/1.88.0")
        self.requires("openssl/3.5.4")
        self.requires("nlohmann_json/3.12.0")

    def configure(self):
        # LLA links exactly one compiled Boost library (llacommon uses
        # Boost::filesystem); everything else it takes header-only. Building the
        # rest would cost far more than the plugin does.
        o = self.options["boost"]
        o.header_only = False
        for library in (
            "chrono", "cobalt", "context", "contract", "coroutine", "fiber",
            "graph", "graph_parallel", "iostreams", "json", "locale", "log",
            "math", "mpi", "nowide", "process", "program_options", "python",
            "random", "regex", "serialization", "stacktrace", "test", "thread",
            "timer", "type_erasure", "url", "wave",
        ):
            setattr(o, "without_" + library, True)
        # On Windows LLA also builds its keyboard-reader hook, a small program
        # that parses its command line with Boost.ProgramOptions.
        if self.settings.os == "Windows":
            o.without_program_options = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
