from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOpenCVConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("opencv/4.14.0")

    def configure(self):
        # The nodes use core + imgproc; camera calibration adds calib3d and
        # objdetect (ChArUco), which bring features2d and flann; the faces
        # (YuNet, SFace) are networks run by dnn. Disable every other module
        # and its third-party deps to keep the build small and fast.
        # (Re-enable a module here when something needs it.)
        o = self.options["opencv"]
        for module in (
            "gapi", "highgui", "imgcodecs", "ml", "photo", "stitching",
            "video", "videoio",
        ):
            setattr(o, module, False)
        o.dnn = True
        o.dnn_cuda = False
        # Third-party deps pulled by the now-disabled modules.
        o.with_eigen = False
        o.with_ffmpeg = False
        o.with_v4l = False
        o.with_tesseract = False
        # ONNX is protobuf; TFLite (flatbuffers) is not read.
        o.with_protobuf = True
        o.with_flatbuffers = False
        o.with_quirc = False
        o.with_gtk = False
        o.with_qt = False
        o.with_wayland = False
        o.with_jpeg = False
        o.with_png = False
        o.with_tiff = False
        o.with_jpeg2000 = False
        o.with_openexr = False
        o.with_webp = False
        o.with_avif = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()

    def deploy(self):
        self.copy("*.so*", dst="bin", keep_path=False)
        self.copy("*.dll", dst="bin", keep_path=False)
        self.copy("*.dylib*", dst="bin", keep_path=False)
