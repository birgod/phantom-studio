#include "PhDlibSteps.hpp"

#include <exception>

#include <dlib/dnn.h>
#include <dlib/image_transforms.h>

namespace {

// dlib's dnn_face_recognition_ex.cpp: the network the model was saved from,
// layer for layer.
template <template <int, template <typename> class, int, typename> class block,
          int N, template <typename> class BN, typename SUBNET>
using residual = dlib::add_prev1<block<N, BN, 1, dlib::tag1<SUBNET>>>;
template <template <int, template <typename> class, int, typename> class block,
          int N, template <typename> class BN, typename SUBNET>
using residual_down = dlib::add_prev2<dlib::avg_pool<
    2, 2, 2, 2, dlib::skip1<dlib::tag2<block<N, BN, 2, dlib::tag1<SUBNET>>>>>>;
template <int N, template <typename> class BN, int stride, typename SUBNET>
using block =
    BN<dlib::con<N, 3, 3, 1, 1,
                 dlib::relu<BN<dlib::con<N, 3, 3, stride, stride, SUBNET>>>>>;
template <int N, typename SUBNET>
using ares = dlib::relu<residual<block, N, dlib::affine, SUBNET>>;
template <int N, typename SUBNET>
using ares_down = dlib::relu<residual_down<block, N, dlib::affine, SUBNET>>;
template <typename SUBNET> using alevel0 = ares_down<256, SUBNET>;
template <typename SUBNET>
using alevel1 = ares<256, ares<256, ares_down<256, SUBNET>>>;
template <typename SUBNET>
using alevel2 = ares<128, ares<128, ares_down<128, SUBNET>>>;
template <typename SUBNET>
using alevel3 = ares<64, ares<64, ares<64, ares_down<64, SUBNET>>>>;
template <typename SUBNET> using alevel4 = ares<32, ares<32, ares<32, SUBNET>>>;
using ResNet = dlib::loss_metric<dlib::fc_no_bias<
    128,
    dlib::avg_pool_everything<
        alevel0<alevel1<alevel2<alevel3<alevel4<dlib::max_pool<
            3, 3, 2, 2,
            dlib::relu<dlib::affine<dlib::con<
                32, 7, 7, 2, 2, dlib::input_rgb_image_sized<150>>>>>>>>>>>>>;

class PhDlibRecogniser final : public PhFaceStep {
  ResNet _net;

public:
  explicit PhDlibRecogniser(ResNet net) : _net(std::move(net)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      const auto picture = phDlibImage(image);
      std::vector<dlib::matrix<dlib::rgb_pixel>> chips;
      std::vector<PhFace *> described;
      for (PhFace &face : faces) {
        const auto shape = phDlibShape(face);
        if (!shape)
          continue;
        dlib::matrix<dlib::rgb_pixel> chip;
        dlib::extract_image_chip(
            picture, dlib::get_face_chip_details(*shape, 150, 0.25), chip);
        chips.push_back(std::move(chip));
        described.push_back(&face);
      }
      if (chips.empty()) {
        if (!faces.empty())
          error = "dlib ResNet aligns a face by dlib's landmarks: choose "
                  "dlib Landmarks.";
        return faces.empty();
      }
      const std::vector<dlib::matrix<float, 0, 1>> descriptors = _net(chips);
      for (size_t i = 0; i < described.size(); ++i) {
        const auto &d = descriptors[i];
        described[i]->descriptor.assign(d.begin(), d.end());
        described[i]->descriptorSpace = "dlib ResNet";
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("dlib ResNet: ") + e.what();
      return false;
    }
  }
};

} // namespace

std::unique_ptr<PhFaceStep> phCreateDlibRecogniser(const std::string &model,
                                                   std::string &error) {
  try {
    ResNet net;
    dlib::deserialize(model) >> net;
    return std::make_unique<PhDlibRecogniser>(std::move(net));
  } catch (const std::exception &) {
    error = "dlib ResNet: '" + model +
            "' is not dlib's recogniser "
            "(dlib_face_recognition_resnet_model_v1.dat).";
    return nullptr;
  }
}
