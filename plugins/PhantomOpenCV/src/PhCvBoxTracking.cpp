#include "PhCvBoxTracking.hpp"
#include <PhImage.hpp>
#include <cmath>
#include <exception>
#include <functional>
#include <opencv2/imgproc.hpp>
#include <opencv2/tracking.hpp>
#include <opencv2/video/tracking.hpp>

namespace {

constexpr const char *kCsrt = "OpenCV CSRT";
constexpr const char *kKcf = "OpenCV KCF";
constexpr const char *kMil = "OpenCV MIL";
constexpr const char *kVit = "OpenCV ViT";
constexpr const char *kNano = "OpenCV Nano";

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

class PhCvTrackerStep final : public PhBoxTrackerStep {
  std::string _name;
  // Makes a tracker anew for each start: OpenCV's keep what they learnt.
  std::function<cv::Ptr<cv::Tracker>()> _make;
  cv::Ptr<cv::Tracker> _tracker;

public:
  PhCvTrackerStep(std::string name, std::function<cv::Ptr<cv::Tracker>()> make)
      : _name(std::move(name)), _make(std::move(make)) {}

  bool start(const PhImage &picture, const PhRectf &box,
             std::string &error) override {
    try {
      _tracker = _make();
      if (!_tracker) {
        error = _name + " could not be made.";
        return false;
      }
      _tracker->init(bgrOf(picture), rectOf(box));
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
      cv::Rect rect = rectOf(box);
      found = _tracker->update(bgrOf(picture), rect);
      score = _tracker->getTrackingScore();
      if (found)
        box = PhRectf(static_cast<float>(rect.x), static_cast<float>(rect.y),
                      static_cast<float>(rect.width),
                      static_cast<float>(rect.height));
      return true;
    } catch (const std::exception &e) {
      error = _name + ": " + e.what();
      return false;
    }
  }
};

class PhCvBoxProvider final : public PhBoxTrackingProvider {
public:
  std::string name() const override { return kPhCvBoxProvider; }

  std::vector<PhBoxMethod> methods() const override {
    std::vector<PhBoxMethod> out(5);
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
    return out;
  }

  std::unique_ptr<PhBoxTrackerStep>
  createStep(const std::string &method,
             const std::vector<std::string> &modelFiles,
             std::string &error) override {
    std::function<cv::Ptr<cv::Tracker>()> make;
    if (method == kCsrt)
      make = [] { return cv::TrackerCSRT::create(); };
    else if (method == kKcf)
      make = [] { return cv::TrackerKCF::create(); };
    else if (method == kMil)
      make = [] { return cv::TrackerMIL::create(); };
    else if (method == kVit && !modelFiles.empty()) {
      cv::TrackerVit::Params params;
      params.net = modelFiles[0];
      make = [params] { return cv::TrackerVit::create(params); };
    } else if (method == kNano && modelFiles.size() >= 2) {
      cv::TrackerNano::Params params;
      params.backbone = modelFiles[0];
      params.neckhead = modelFiles[1];
      make = [params] { return cv::TrackerNano::create(params); };
    } else {
      error = "'" + method + "' is not OpenCV's, or is short of a model.";
      return nullptr;
    }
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
    return std::make_unique<PhCvTrackerStep>(method, std::move(make));
  }
};

} // namespace

std::shared_ptr<PhBoxTrackingProvider> phCreateCvBoxProvider() {
  return std::make_shared<PhCvBoxProvider>();
}
