from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomOpenVDBConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # As PhantomCycles has all of these, so that they are built once.
        self.requires("openvdb/12.1.1")
        self.requires("boost/1.88.0", override=True)
        self.requires("zstd/1.6.0", override=True)

    def configure(self):
        # As USD's recipe has it, so that there is one TBB in a process.
        self.options["onetbb"].tbbmalloc = False
        self.options["onetbb"].tbbbind = False
        # OpenVDB's recipe asks for one library of it, which needs two more.
        boost = self.options["boost"]
        for name in (
            "chrono", "cobalt", "context", "contract", "coroutine", "fiber",
            "graph", "graph_parallel", "json", "locale", "log", "math", "mpi",
            "nowide", "process", "program_options", "python", "serialization",
            "stacktrace", "test", "thread", "timer", "type_erasure", "url",
            "wave",
        ):
            setattr(boost, "without_" + name, True)
        boost.zlib = False
        boost.bzip2 = False

    def generate(self):
        CMakeDeps(self).generate()
