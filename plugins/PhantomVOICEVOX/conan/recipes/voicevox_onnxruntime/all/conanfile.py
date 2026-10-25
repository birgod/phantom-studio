import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# The prebuilt VOICEVOX ONNX Runtime. Not linked: VOICEVOX CORE loads it by
# path at run time, so it is data to the plugin, shipped in its bundle. Its
# terms (TERMS.txt) allow redistribution inside an application and ask for a
# VOICEVOX credit; they ship as the package's LICENSE.
class VoicevoxOnnxruntimeConan(ConanFile):
    name = "voicevox_onnxruntime"
    description = "VOICEVOX ONNX Runtime: the runtime VOICEVOX CORE runs on"
    topics = ("tts", "voicevox", "onnxruntime")
    url = "https://github.com/VOICEVOX/onnxruntime-builder"
    homepage = "https://voicevox.hiroshiba.jp/"
    license = "LicenseRef-VOICEVOX-ONNX-Runtime"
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
                f"VOICEVOX ONNX Runtime {self.version} has no release for "
                f"{self.settings.os}/{self.settings.arch}"
            )

    def package_id(self):
        # A binary download: the compiler and build type change nothing.
        del self.info.settings.compiler
        del self.info.settings.build_type

    def build(self):
        get(self, **self._source(), strip_root=True)

    def package(self):
        licenses = os.path.join(self.package_folder, "licenses")
        copy(self, "TERMS.txt", self.build_folder, licenses)
        os.replace(os.path.join(licenses, "TERMS.txt"),
                   os.path.join(licenses, "LICENSE.txt"))
        copy(self, "third-party-notices.html", self.build_folder, licenses)
        os.replace(os.path.join(licenses, "third-party-notices.html"),
                   os.path.join(licenses, "NOTICE.html"))
        # The library alone: no unversioned symlink, no import library -- it
        # is opened by path, never linked.
        lib = os.path.join(self.build_folder, "lib")
        out = os.path.join(self.package_folder, "lib")
        copy(self, "libvoicevox_onnxruntime.so.*", lib, out)
        copy(self, "libvoicevox_onnxruntime.*.dylib", lib, out)
        copy(self, "voicevox_onnxruntime.dll", lib, out)

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.bindirs = []
        self.cpp_info.libs = []
