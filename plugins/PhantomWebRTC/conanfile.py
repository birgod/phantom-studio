from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomWebRTCConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The recipe is the plugin's own (conan/recipes/libdatachannel):
        # conan-center's stops at 0.24.0.
        self.requires("libdatachannel/0.24.6")
        # Browsers send and expect Opus, and Media Foundation has no Opus codec,
        # so the plugin carries libopus itself on every platform.
        self.requires("opus/1.6.1")

    def configure(self):
        # Everything is taken into the module: nothing to ship beside it, and
        # this OpenSSL cannot meet another plugin's (or the engine's mbedTLS)
        # at load time.
        self.options["libdatachannel"].shared = False
        # DTLS needs OpenSSL: the recipe's mbedTLS build does not compile.
        self.options["libdatachannel"].with_ssl = "openssl"
        # Signalling is WHIP/WHEP over the engine's HTTP server.
        self.options["libdatachannel"].with_websocket = False
        self.options["openssl"].shared = False
        self.options["opus"].shared = False
        # SRTP's AES-GCM, which browsers prefer, comes from OpenSSL's crypto;
        # libsrtp's own has only AES-CM.
        self.options["libsrtp"].with_openssl = True

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
