from conan import ConanFile
from conan.tools.cmake import CMakeDeps, CMakeToolchain


class PhantomOpenCVConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        # The plugin's own recipe (conan/recipes/opencv): OpenCV 5 with its
        # contrib modules, which conan-center does not have.
        self.requires("opencv/5.1.0")

    def configure(self):
        o = self.options["opencv"]
        # The nodes use core + imgproc. Camera calibration is calib (with
        # geometry and stereo) and objdetect's ChArUco; the camera rig matches
        # SIFT (features); the faces are YuNet and SFace, networks dnn runs
        # (ONNX, so protobuf), and the Haar cascade, contrib's xobjdetect since
        # OpenCV 5 (which brings imgcodecs, without any image format: the
        # engine reads pictures itself). Optical flow (DIS, Farneback,
        # Lucas-Kanade) and the MIL / ViT / Nano box trackers are video; CSRT
        # and KCF are contrib's tracking. The modules they require come along.
        o.modules = ("core,imgproc,calib,features,objdetect,dnn,xobjdetect,"
                     "video,tracking")
        o.with_protobuf = True
        o.with_png = False
        o.with_jpeg = False
        o.with_tiff = False

    def generate(self):
        CMakeDeps(self).generate()
        CMakeToolchain(self).generate()
