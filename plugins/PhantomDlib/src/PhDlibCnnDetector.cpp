#include "PhDlibSteps.hpp"

#include <exception>

#include <dlib/dnn.h>

namespace {

// dlib's dnn_mmod_face_detection_ex.cpp: the network the model was saved
// from, layer for layer.
template <long N, typename SUBNET>
using con5d = dlib::con<N, 5, 5, 2, 2, SUBNET>;
template <long N, typename SUBNET>
using con5 = dlib::con<N, 5, 5, 1, 1, SUBNET>;
template <typename SUBNET>
using downsampler = dlib::relu<dlib::affine<
    con5d<32, dlib::relu<dlib::affine<
                  con5d<32, dlib::relu<dlib::affine<con5d<16, SUBNET>>>>>>>>>;
template <typename SUBNET>
using rcon5 = dlib::relu<dlib::affine<con5<45, SUBNET>>>;
using MmodNet = dlib::loss_mmod<
    dlib::con<1, 9, 9, 1, 1,
              rcon5<rcon5<rcon5<downsampler<
                  dlib::input_rgb_image_pyramid<dlib::pyramid_down<6>>>>>>>>;

class PhDlibCnnDetector final : public PhFaceStep {
  MmodNet _net;
  int _doublings = 0;

public:
  PhDlibCnnDetector(MmodNet net, int doublings)
      : _net(std::move(net)), _doublings(doublings) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      auto picture = phDlibImage(image);
      phDlibDouble(picture, _doublings);
      faces.clear();
      for (const dlib::mmod_rect &found : _net(picture)) {
        PhFace face;
        phSetFaceBox(face, phDlibUndouble(found.rect, _doublings));
        face.score = static_cast<float>(found.detection_confidence);
        faces.push_back(std::move(face));
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("dlib CNN: ") + e.what();
      return false;
    }
  }
};

} // namespace

std::unique_ptr<PhFaceStep>
phCreateDlibCnnDetector(const std::string &model,
                        const PhFaceStepOptions &options, std::string &error) {
  try {
    MmodNet net;
    dlib::deserialize(model) >> net;
    return std::make_unique<PhDlibCnnDetector>(std::move(net),
                                               phDlibDoublings(options));
  } catch (const std::exception &) {
    error = "dlib CNN: '" + model +
            "' is not dlib's face detector (mmod_human_face_detector.dat).";
    return nullptr;
  }
}
