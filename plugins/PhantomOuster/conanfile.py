from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOusterConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    # Receiving and replaying only: OSF files, the visualiser and SLAM are
    # their own projects with their own dependencies (Ceres, TBB, GLFW).
    default_options = {
        "ouster_sdk/*:shared": False,
        "ouster_sdk/*:build_sensor": True,
        "ouster_sdk/*:build_pcap": True,
        "ouster_sdk/*:build_osf": False,
        "ouster_sdk/*:build_mapping": False,
        "ouster_sdk/*:build_viz": False,
        # 2.0's ouster_algorithm (always built, unused here) runs one loop on
        # TBB; without it the loop runs serially and onetbb stays out.
        "ouster_sdk/*:with_tbb": False,
        # The SDK uses libtins only to put fragmented UDP back together; its
        # TCP stream tracking pulls in a whole compiled Boost, and WPA2 a
        # second use of OpenSSL.
        "libtins/*:with_ack_tracker": False,
        "libtins/*:with_tcp_stream_custom_data": False,
        "libtins/*:with_wpa2": False,
        "libtins/*:with_dot11": False,
    }

    def requirements(self):
        # The plugin's own recipe (conan/recipes/ouster_sdk): conan-center's
        # stops at 1.0.1.
        self.requires("ouster_sdk/2.0.0")
        # The engine's Eigen, not the 3.4 the SDK's recipe asks for: its
        # headers hand Eigen types across (the XYZ lookup table, the frame's
        # fields), and two versions in one module are two definitions of the
        # same inline functions, of which the linker keeps one each.
        self.requires("eigen/5.0.1", override=True)

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
