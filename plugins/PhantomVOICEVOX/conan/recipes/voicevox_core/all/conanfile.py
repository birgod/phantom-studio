import glob
import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# The prebuilt C API of VOICEVOX CORE (MIT from 0.16). It loads its ONNX
# Runtime itself at run time (voicevox_onnxruntime_load_once), so nothing else
# is linked; that runtime is the voicevox_onnxruntime recipe, and the voice
# models are the project's, each under its own terms.
class VoicevoxCoreConan(ConanFile):
    name = "voicevox_core"
    description = "VOICEVOX CORE: Japanese text to speech (C API, prebuilt)"
    topics = ("tts", "speech", "voicevox")
    url = "https://github.com/VOICEVOX/voicevox_core"
    homepage = "https://voicevox.hiroshiba.jp/"
    license = "MIT"
    package_type = "shared-library"
    settings = "os", "arch", "compiler", "build_type"

    def _source(self):
        return (
            self.conan_data["sources"][self.version]
            .get(str(self.settings.os), {})
            .get(str(self.settings.arch))
        )

    def validate(self):
        if not self._source():
            raise ConanInvalidConfiguration(
                f"VOICEVOX CORE {self.version} has no release for "
                f"{self.settings.os}/{self.settings.arch}"
            )

    def package_id(self):
        # A binary download: the compiler and build type change nothing.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        get(self, **self._source(), strip_root=True)

    def package(self):
        copy(self, "LICENSE", self.build_folder,
             os.path.join(self.package_folder, "licenses"))
        copy(self, "*.h", os.path.join(self.build_folder, "include"),
             os.path.join(self.package_folder, "include"))
        lib = os.path.join(self.build_folder, "lib")
        copy(self, "*.so*", lib, os.path.join(self.package_folder, "lib"))
        copy(self, "*.dylib", lib, os.path.join(self.package_folder, "lib"))
        copy(self, "*.lib", lib, os.path.join(self.package_folder, "lib"))
        copy(self, "*.dll", lib, os.path.join(self.package_folder, "bin"))
        if self.settings.os == "Macos":
            # The release names its library by where its CI built it, which a
            # module linked to it would look for: @rpath finds it beside the
            # module. The edit voids the signature, which arm64 will not load.
            for dylib in glob.glob(os.path.join(self.package_folder, "lib", "*.dylib")):
                if not os.path.islink(dylib):
                    name = os.path.basename(dylib)
                    self.run(f'install_name_tool -id "@rpath/{name}" "{dylib}"')
                    self.run(f'codesign --force --sign - "{dylib}"')

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "voicevox_core")
        self.cpp_info.set_property("cmake_target_name",
                                   "voicevox_core::voicevox_core")
        self.cpp_info.libs = ["voicevox_core"]
