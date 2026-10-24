import os

from conan import ConanFile
from conan.tools.files import copy, get

required_conan_version = ">=2.1"


# Data only: the compiled dictionary, in res/open_jtalk_dic_utf_8-<version>.
class OpenJtalkDicConan(ConanFile):
    name = "open_jtalk_dic"
    description = "Open JTalk's Japanese dictionary (NAIST-jdic), UTF-8"
    topics = ("tts", "japanese", "dictionary")
    url = "https://github.com/r9y9/open_jtalk"
    homepage = "https://open-jtalk.sourceforge.net/"
    license = "BSD-3-Clause"
    no_copy_source = True

    def _name(self):
        return f"open_jtalk_dic_utf_8-{self.version}"

    def build(self):
        get(self, **self.conan_data["sources"][self.version])

    def package(self):
        source = os.path.join(self.build_folder, self._name())
        copy(self, "COPYING", source, os.path.join(self.package_folder,
                                                   "licenses"))
        copy(self, "*", source,
             os.path.join(self.package_folder, "res", self._name()))

    def package_info(self):
        self.cpp_info.includedirs = []
        self.cpp_info.libdirs = []
        self.cpp_info.bindirs = []
        self.cpp_info.resdirs = ["res"]
