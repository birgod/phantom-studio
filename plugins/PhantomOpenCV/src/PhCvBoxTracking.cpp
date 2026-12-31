#include "PhCvBoxTracking.hpp"

#include <core/PhImage.hpp>

#include <cmath>
#include <cstdlib>
#include <exception>
#include <functional>
#include <type_traits>

#include <opencv2/imgproc.hpp>
#include <opencv2/tracking.hpp>
#include <opencv2/tracking/tracking_legacy.hpp>
#include <opencv2/video/tracking.hpp>

namespace {

constexpr const char *kCsrt = "OpenCV CSRT";
constexpr const char *kKcf = "OpenCV KCF";
constexpr const char *kMil = "OpenCV MIL";
constexpr const char *kVit = "OpenCV ViT";
constexpr const char *kNano = "OpenCV Nano";
constexpr const char *kDaSiamRpn = "OpenCV DaSiamRPN";
constexpr const char *kBoosting = "OpenCV Boosting";
constexpr const char *kMosse = "OpenCV MOSSE";
constexpr const char *kMedianFlow = "OpenCV MedianFlow";
constexpr const char *kTld = "OpenCV TLD";

// The engine hands pictures over as RGB; OpenCV's trackers take BGR (the
// networks swap it back themselves).
cv::Mat bgrOf(const PhImage &image) {
  const cv::Mat rgb(image.height(), image.width(), CV_8UC3,
                    const_cast<uint8_t *>(image.data()),
                    static_cast<size_t>(image.width()) * 3);
  cv::Mat bgr;
  cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
  return bgr;
}

cv::Rect rectOf(const PhRectf &box) {
  const int x0 = static_cast<int>(std::lround(box.x()));
  const int y0 = static_cast<int>(std::lround(box.y()));
  const int x1 = static_cast<int>(std::lround(box.x() + box.width()));
  const int y1 = static_cast<int>(std::lround(box.y() + box.height()));
  return cv::Rect(x0, y0, x1 - x0, y1 - y0);
}

// While there is one, random numbers are drawn as in a process that has drawn
// none; what is drawn after goes on from what was drawn before.
class PhFreshDraws {
  unsigned _next = static_cast<unsigned>(std::rand());
  cv::RNG _rng = cv::theRNG();

public:
  PhFreshDraws() {
    std::srand(1);
    cv::theRNG() = cv::RNG();
  }
  ~PhFreshDraws() {
    std::srand(_next);
    cv::theRNG() = _rng;
  }
  PhFreshDraws(const PhFreshDraws &) = delete;
  PhFreshDraws &operator=(const PhFreshDraws &) = delete;
};

// One of OpenCV's trackers: the current API (cv::Tracker, whole-pixel boxes,
// a score from the networks) or the legacy one (cv::legacy::Tracker, boxes
// below a pixel, no score, init and update that both say whether they could).
template <typename Tracker>
class PhCvTrackerStep final : public PhBoxTrackerStep {
  static constexpr bool kLegacy =
      std::is_base_of_v<cv::legacy::Tracker, Tracker>;
  std::string _name;
  // Makes a tracker anew for each start: OpenCV's keep what they learnt.
  std::function<cv::Ptr<Tracker>()> _make;
  cv::Ptr<Tracker> _tracker;

public:
  PhCvTrackerStep(std::string name, std::function<cv::Ptr<Tracker>()> make)
      : _name(std::move(name)), _make(std::move(make)) {}

  bool start(const PhImage &picture, const PhRectf &box,
             std::string &error) override {
    // MIL draws what it looks at in the thing, and with some draws slides off
    // it: started alike, it is to follow alike.
    const PhFreshDraws draws;
    try {
      _tracker = _make();
      if (!_tracker) {
        error = _name + " could not be made.";
        return false;
      }
      if constexpr (kLegacy) {
        if (!_tracker->init(
                bgrOf(picture),
                cv::Rect2d(box.x(), box.y(), box.width(), box.height()))) {
          error = _name + " could not learn what is in the box.";
          _tracker.release();
          return false;
        }
      } else {
        _tracker->init(bgrOf(picture), rectOf(box));
      }
      return true;
    } catch (const std::exception &e) {
      error = _name + ": " + e.what();
      _tracker.release();
      return false;
    }
  }

  bool follow(const PhImage &picture, PhRectf &box, float &score, bool &found,
              std::string &error) override {
    if (!_tracker) {
      error = _name + " was not started.";
      return false;
    }
    try {
      if constexpr (kLegacy) {
        cv::Rect2d rect(box.x(), box.y(), box.width(), box.height());
        found = _tracker->update(bgrOf(picture), rect);
        score = -1.0f;
        if (found)
          box = PhRectf(static_cast<float>(rect.x), static_cast<float>(rect.y),
                        static_cast<float>(rect.width),
                        static_cast<float>(rect.height));
      } else {
        cv::Rect rect = rectOf(box);
        found = _tracker->update(bgrOf(picture), rect);
        score = _tracker->getTrackingScore();
        if (found)
          box = PhRectf(static_cast<float>(rect.x), static_cast<float>(rect.y),
                        static_cast<float>(rect.width),
                        static_cast<float>(rect.height));
      }
      return true;
    } catch (const std::exception &e) {
      error = _name + ": " + e.what();
      return false;
    }
  }
};

template <typename Tracker>
std::unique_ptr<PhBoxTrackerStep> stepOf(const std::string &method,
                                         std::function<cv::Ptr<Tracker>()> make,
                                         std::string &error) {
  // A network that does not load says so now, not at the first start.
  try {
    if (!make()) {
      error = method + " could not be made.";
      return nullptr;
    }
  } catch (const std::exception &e) {
    error = method + ": the model does not load (" + e.what() + ").";
    return nullptr;
  }
  return std::make_unique<PhCvTrackerStep<Tracker>>(method, std::move(make));
}

class PhCvBoxProvider final : public PhBoxTrackingProvider {
public:
  std::string name() const override { return kPhCvBoxProvider; }

  std::vector<PhBoxMethod> methods() const override {
    std::vector<PhBoxMethod> out(10);
    out[0].name = kCsrt;
    out[0].description = "Correlation filter with channel and spatial "
                         "reliability: sure, slower.";
    out[1].name = kKcf;
    out[1].description = "Kernelized correlation filters: quick; loses a "
                         "thing that turns or grows much.";
    out[2].name = kMil;
    out[2].description = "Multiple instance learning: steady; never says lost.";
    out[3].name = kVit;
    out[3].models = {"model"};
    out[3].modelType = "ModelResource";
    out[3].scores = true;
    out[3].description = "A vision transformer (object_tracking_vittrack_*."
                         "onnx): sure, says how sure.";
    out[4].name = kNano;
    out[4].models = {"backbone", "head"};
    out[4].modelType = "ModelResource";
    out[4].scores = true;
    out[4].description = "NanoTrack (nanotrack_backbone_sim.onnx and "
                         "nanotrack_head_sim.onnx): the quickest network.";
    out[5].name = kDaSiamRpn;
    out[5].models = {"model", "kernel_cls1", "kernel_r1"};
    out[5].modelType = "ModelResource";
    out[5].scores = true;
    out[5].description =
        "DaSiamRPN (dasiamrpn_model.onnx, "
        "dasiamrpn_kernel_cls1.onnx, dasiamrpn_kernel_r1.onnx).";
    out[6].name = kMosse;
    out[6].description =
        "MOSSE (legacy): the quickest; keeps the box's size. As OpenCV 5 "
        "has it, it often loses the thing at once.";
    out[7].name = kMedianFlow;
    out[7].description = "MedianFlow (legacy): points followed forward and "
                         "back; says lost when they disagree. Smooth motion.";
    out[8].name = kTld;
    out[8].description = "TLD (legacy): follows, learns and finds it again "
                         "after it was gone; jumpy, slow.";
    out[9].name = kBoosting;
    out[9].description = "Boosting (legacy): the oldest; keeps the box's "
                         "size.";
    return out;
  }

  std::unique_ptr<PhBoxTrackerStep>
  createStep(const std::string &method,
             const std::vector<std::string> &modelFiles,
             std::string &error) override {
    using Make = std::function<cv::Ptr<cv::Tracker>()>;
    using MakeLegacy = std::function<cv::Ptr<cv::legacy::Tracker>()>;
    if (method == kCsrt)
      return stepOf<cv::Tracker>(
          method, Make([] { return cv::TrackerCSRT::create(); }), error);
    if (method == kKcf)
      return stepOf<cv::Tracker>(
          method, Make([] { return cv::TrackerKCF::create(); }), error);
    if (method == kMil)
      return stepOf<cv::Tracker>(
          method, Make([] { return cv::TrackerMIL::create(); }), error);
    if (method == kVit && !modelFiles.empty()) {
      cv::TrackerVit::Params params;
      params.net = modelFiles[0];
      return stepOf<cv::Tracker>(
          method, Make([params] { return cv::TrackerVit::create(params); }),
          error);
    }
    if (method == kNano && modelFiles.size() >= 2) {
      cv::TrackerNano::Params params;
      params.backbone = modelFiles[0];
      params.neckhead = modelFiles[1];
      return stepOf<cv::Tracker>(
          method, Make([params] { return cv::TrackerNano::create(params); }),
          error);
    }
    if (method == kDaSiamRpn && modelFiles.size() >= 3) {
      cv::TrackerDaSiamRPN::Params params;
      params.model = modelFiles[0];
      params.kernel_cls1 = modelFiles[1];
      params.kernel_r1 = modelFiles[2];
      return stepOf<cv::Tracker>(method, Make([params] {
                                   return cv::TrackerDaSiamRPN::create(params);
                                 }),
                                 error);
    }
    if (method == kMosse)
      return stepOf<cv::legacy::Tracker>(
          method, MakeLegacy([] { return cv::legacy::TrackerMOSSE::create(); }),
          error);
    if (method == kMedianFlow)
      return stepOf<cv::legacy::Tracker>(
          method,
          MakeLegacy([] { return cv::legacy::TrackerMedianFlow::create(); }),
          error);
    if (method == kTld)
      return stepOf<cv::legacy::Tracker>(
          method, MakeLegacy([] { return cv::legacy::TrackerTLD::create(); }),
          error);
    if (method == kBoosting)
      return stepOf<cv::legacy::Tracker>(
          method,
          MakeLegacy([] { return cv::legacy::TrackerBoosting::create(); }),
          error);
    error = "'" + method + "' is not OpenCV's, or is short of a model.";
    return nullptr;
  }
};

} // namespace

std::shared_ptr<PhBoxTrackingProvider> phCreateCvBoxProvider() {
  return std::make_shared<PhCvBoxProvider>();
}
