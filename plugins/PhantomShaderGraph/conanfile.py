from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomShaderGraphConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def build_requirements(self):
        # The program alone: it goes into the bundle and the module links none
        # of it. Built as tools are, whatever the module's build type.
        self.tool_requires("glslang/1.4.357.0", options={
            "build_executables": True,
            "enable_optimizer": False,
        })

    def generate(self):
        deps = CMakeDeps(self)
        deps.build_context_activated = ["glslang"]
        deps.generate()
