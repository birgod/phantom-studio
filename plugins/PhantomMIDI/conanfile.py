from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomMIDIConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # RtMidi (MIT) goes into the module. On Linux it needs ALSA, which is
    # LGPL-2.1 and finds its configuration where it was built: linked
    # dynamically, and the system's own is what runs (see
    # cmake/PhPluginBundle.cmake).
    default_options = {
        "rtmidi/*:shared": False,
        "libalsa/*:shared": True,
    }

    def requirements(self):
        self.requires("rtmidi/6.0.0")

    def generate(self):
        CMakeDeps(self).generate()
