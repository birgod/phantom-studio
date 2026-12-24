#include "PhCvBackgroundNode.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhShowClock.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include "PhCvImage.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <opencv2/imgproc.hpp>
#include <opencv2/video/background_segm.hpp>

namespace {

// While it learns, each picture counts as much as those before it, up to this
// many.
constexpr int kHistory = 500;
// How much of the time a pixel has to have looked some way for that to be
// background: what is new becomes it once it has the rest.
constexpr double kShare = 0.9;
// Pictures it learns from at least, however short the time.
constexpr int kFewest = 5;
// A gap longer than this (seconds) is one nobody looked in: it does not make
// what stands there now background at once.
constexpr double kLongestStep = 0.5;

} // namespace

struct PhCvBackgroundNode::Impl {
  float learnTime = 2.0f;
  float absorbTime = 300.0f;
  float threshold = 4.0f;
  bool ignoreShadows = true;
  int clean = 1;

  cv::Ptr<cv::BackgroundSubtractorMOG2> model;
  cv::Size size;
  int type = 0;
  int learned = 0; // pictures, since it began to learn
  int64_t beganNs = 0;
  int64_t lastNs = 0;
  bool ready = false;
  // Kept, so that another picture is never at its address.
  std::shared_ptr<const PhImage> last;
  uint64_t learnRevision = 0;

  void forget() {
    model.reset();
    learned = 0;
    ready = false;
    last.reset();
  }
};

PhCvBackgroundNode::PhCvBackgroundNode() : _impl(std::make_unique<Impl>()) {
  setName("Background Difference");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addExecInput("learn");
  addOutput("mask", "image");
  addOutput("background", "image");
  addOutput("ready", "bool");
}

PhCvBackgroundNode::~PhCvBackgroundNode() = default;

#define PH_BACKGROUND_FIELD(Type, Getter, Setter, member, name, limit)         \
  Type PhCvBackgroundNode::Getter() const { return _impl->member; }            \
  void PhCvBackgroundNode::Setter(Type value) {                                \
    value = limit;                                                             \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    notifyPropertyChanged(name);                                               \
  }
PH_BACKGROUND_FIELD(float, learnTime, setLearnTime, learnTime, "learnTime",
                    std::max(value, 0.0f))
PH_BACKGROUND_FIELD(float, absorbTime, setAbsorbTime, absorbTime, "absorbTime",
                    std::max(value, 0.0f))
PH_BACKGROUND_FIELD(float, threshold, setThreshold, threshold, "threshold",
                    std::clamp(value, 0.5f, 50.0f))
PH_BACKGROUND_FIELD(bool, ignoreShadows, setIgnoreShadows, ignoreShadows,
                    "ignoreShadows", value)
PH_BACKGROUND_FIELD(int, clean, setClean, clean, "clean",
                    std::clamp(value, 0, 50))
#undef PH_BACKGROUND_FIELD

void PhCvBackgroundNode::onStart() {
  _impl->forget();
  _impl->learnRevision = findInput("learn")->revision();
}

void PhCvBackgroundNode::process() {
  Impl &s = *_impl;
  const uint64_t pulse = findInput("learn")->revision();
  if (std::exchange(s.learnRevision, pulse) != pulse)
    s.forget();

  const auto picture = findInput("image")->value().getAs<PhImage>();
  // A missed picture changes nothing of what was learned.
  const auto read =
      picture
          ? PhImageOps::convert(*picture, picture->format() == PhPixelFormat::R8
                                              ? PhPixelFormat::R8
                                              : PhPixelFormat::RGB8)
          : nullptr;
  const cv::Mat mat = read ? PhCv::toMat(*read) : cv::Mat();
  if (mat.empty()) {
    findOutput("mask")->setValue(PhVariant());
    findOutput("ready")->setValue(s.ready);
    return;
  }
  if (mat.size() != s.size || mat.type() != s.type) {
    s.forget();
    s.size = mat.size();
    s.type = mat.type();
  }

  const int64_t now = PhShowClock::now();
  // The same picture again, for a setting that changed, teaches nothing.
  const bool isNew = picture != s.last;
  s.last = picture;
  if (!s.model) {
    s.model = cv::createBackgroundSubtractorMOG2(kHistory);
    s.model->setBackgroundRatio(kShare);
    s.beganNs = s.lastNs = now;
  }
  s.model->setVarThreshold(s.threshold * s.threshold);
  s.model->setDetectShadows(s.ignoreShadows && mat.channels() == 3);
  s.model->setShadowValue(0);

  double rate = 0.0;
  if (isNew) {
    const double step = std::clamp(static_cast<double>(now - s.lastNs) / 1e9,
                                   0.0, kLongestStep);
    s.lastNs = now;
    if (!s.ready)
      rate = -1.0; // by how many there were
    else if (s.absorbTime > 0.0f)
      // What is always there keeps `kShare` of its weight for that long.
      rate = 1.0 - std::pow(kShare, step / s.absorbTime);
  }

  cv::Mat mask;
  s.model->apply(mat, mask, rate);
  if (!s.ready) {
    mask.setTo(0);
    if (isNew)
      ++s.learned;
    s.ready = s.learned >= kFewest &&
              static_cast<double>(now - s.beganNs) / 1e9 >= s.learnTime;
  } else if (s.clean > 0) {
    const cv::Mat kernel = cv::getStructuringElement(
        cv::MORPH_ELLIPSE, cv::Size(2 * s.clean + 1, 2 * s.clean + 1));
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel);
  }
  cv::Mat background;
  s.model->getBackgroundImage(background);

  const auto shown = PhCv::toImage(background);
  findOutput("mask")->setValue(PhVariant(PhCv::toImage(mask)));
  findOutput("background")->setValue(shown ? PhVariant(shown) : PhVariant());
  findOutput("ready")->setValue(s.ready);
}

PH_REGISTRATION {
  PhType<PhCvBackgroundNode>("CvBackgroundNode")
      .module("OpenCV")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "CV")
      .typeMeta(PhMeta::Label, "Background Difference")
      .property("learnTime", &PhCvBackgroundNode::learnTime,
                &PhCvBackgroundNode::setLearnTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long to look at what is always there, from the first picture "
            "on and after each pulse at learn.")
      .property("absorbTime", &PhCvBackgroundNode::absorbTime,
                &PhCvBackgroundNode::setAbsorbTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long something new has to stay as it is to become background; "
            "slow changes of the light are followed too. 0: never, for people "
            "who stand still for long.")
      .property("threshold", &PhCvBackgroundNode::threshold,
                &PhCvBackgroundNode::setThreshold)
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 50.0)
      .meta(PhMeta::Description,
            "How far from the background a pixel has to be, in standard "
            "deviations of what it varies by. Lower finds more, noise too.")
      .property("ignoreShadows", &PhCvBackgroundNode::ignoreShadows,
                &PhCvBackgroundNode::setIgnoreShadows)
      .meta(PhMeta::Description,
            "Leave out what is only darker in the same colour. Grey pictures "
            "keep everything.")
      .property("clean", &PhCvBackgroundNode::clean,
                &PhCvBackgroundNode::setClean)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 50)
      .meta(PhMeta::Description,
            "Pixels: takes out smaller specks and closes smaller gaps. 0: "
            "neither.");
}
