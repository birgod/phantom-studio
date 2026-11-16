#include "scene/graph/nodes/cv/PhTrackDetectionsNode.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <iterator>
#include <set>

namespace {

constexpr int64_t kColumns = 13;
// A gap longer than this is the stream having stopped, not how things move.
constexpr float kLongestStep = 1.0f;

PhImagePainter::Colour colourOf(int id) {
  // Golden-ratio hues: neighbouring ids far apart.
  const float hue = std::fmod(static_cast<float>(id) * 0.618034f, 1.0f) * 6.0f;
  const float f = hue - std::floor(hue);
  const auto c = [](float v) { return static_cast<uint8_t>(55 + 200 * v); };
  switch (static_cast<int>(hue)) {
  case 0:
    return {c(1), c(f), c(0)};
  case 1:
    return {c(1 - f), c(1), c(0)};
  case 2:
    return {c(0), c(1), c(f)};
  case 3:
    return {c(0), c(1 - f), c(1)};
  case 4:
    return {c(f), c(0), c(1)};
  default:
    return {c(1), c(0), c(1 - f)};
  }
}

} // namespace

struct PhTrackDetectionsNode::Impl {
  PhDetectionTrackerOptions options;
  PhDetectionTracker tracker;
  float fixedStep = 0.0f;
  int64_t lastNs = 0;
  std::set<int> known;
  std::deque<std::pair<int, bool>> news;
};

PhTrackDetectionsNode::PhTrackDetectionsNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Track Detections");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("step");
  addInput("detections", "tensor");
  addInput("features", "tensor");
  addInput("image", "image");
  addOutput("tracks", "tensor");
  addOutput("count", "number");
  addOutput("id", "number");
  addOutput("image", "image");
  addExecOutput("stepped");
  addExecOutput("appeared");
  addExecOutput("disappeared");
}

PhTrackDetectionsNode::~PhTrackDetectionsNode() = default;

PhDetectionTrackerMethod PhTrackDetectionsNode::getMethod() const {
  return _impl->options.method;
}
void PhTrackDetectionsNode::setMethod(PhDetectionTrackerMethod method) {
  if (_impl->options.method == method)
    return;
  _impl->options.method = method;
  notifyPropertyChanged("method");
}

#define PH_TRACK_FIELD(Type, Getter, Setter, member, name, limit)              \
  Type PhTrackDetectionsNode::Getter() const { return _impl->options.member; } \
  void PhTrackDetectionsNode::Setter(Type value) {                             \
    value = limit;                                                             \
    if (_impl->options.member == value)                                        \
      return;                                                                  \
    _impl->options.member = value;                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_TRACK_FIELD(float, getHighScore, setHighScore, highScore, "highScore",
               std::clamp(value, 0.0f, 1.0f))
PH_TRACK_FIELD(float, getLowScore, setLowScore, lowScore, "lowScore",
               std::clamp(value, 0.0f, 1.0f))
PH_TRACK_FIELD(float, getNewTrackScore, setNewTrackScore, newTrackScore,
               "newTrackScore", std::clamp(value, 0.0f, 1.0f))
PH_TRACK_FIELD(float, getMatchOverlap, setMatchOverlap, matchOverlap,
               "matchOverlap", std::clamp(value, 0.0f, 1.0f))
PH_TRACK_FIELD(float, getLowMatchOverlap, setLowMatchOverlap, lowMatchOverlap,
               "lowMatchOverlap", std::clamp(value, 0.0f, 1.0f))
PH_TRACK_FIELD(int, getConfirmHits, setConfirmHits, confirmHits, "confirmHits",
               std::max(value, 1))
PH_TRACK_FIELD(float, getLostTime, setLostTime, lostTime, "lostTime",
               std::max(value, 0.0f))
PH_TRACK_FIELD(float, getFrameRate, setFrameRate, frameRate, "frameRate",
               std::max(value, 1.0f))
PH_TRACK_FIELD(float, getInertia, setInertia, inertia, "inertia",
               std::max(value, 0.0f))
PH_TRACK_FIELD(float, getAppearanceDistance, setAppearanceDistance,
               appearanceDistance, "appearanceDistance",
               std::clamp(value, 0.0f, 1.0f))
#undef PH_TRACK_FIELD

float PhTrackDetectionsNode::getFixedStep() const { return _impl->fixedStep; }
void PhTrackDetectionsNode::setFixedStep(float seconds) {
  seconds = std::max(seconds, 0.0f);
  if (_impl->fixedStep == seconds)
    return;
  _impl->fixedStep = seconds;
  notifyPropertyChanged("fixedStep");
}

const PhDetectionTracker &PhTrackDetectionsNode::tracker() const {
  return _impl->tracker;
}

void PhTrackDetectionsNode::onStart() {
  _impl->tracker.reset();
  _impl->lastNs = 0;
  _impl->known.clear();
  _impl->news.clear();
}

void PhTrackDetectionsNode::process() {
  std::vector<PhDetection> detections;
  if (const auto rows = findInput("detections")->value().getAs<PhTensor>();
      rows && rows->floatData() && rows->rank() == 2 && rows->dim(1) >= 4) {
    const int64_t width = rows->dim(1);
    for (int64_t i = 0; i < rows->dim(0); ++i) {
      const float *r = rows->floatData() + i * width;
      PhDetection d;
      d.x = r[0];
      d.y = r[1];
      d.width = r[2];
      d.height = r[3];
      d.score = width > 4 ? r[4] : 1.0f;
      d.label = width > 5 ? static_cast<int>(std::lround(r[5])) : 0;
      detections.push_back(d);
    }
  }
  std::vector<std::vector<float>> features;
  if (const auto rows = findInput("features")->value().getAs<PhTensor>();
      rows && rows->floatData() && rows->rank() == 2 &&
      rows->dim(0) == static_cast<int64_t>(detections.size())) {
    const int64_t width = rows->dim(1);
    for (int64_t i = 0; i < rows->dim(0); ++i)
      features.emplace_back(rows->floatData() + i * width,
                            rows->floatData() + (i + 1) * width);
  }

  float dt = _impl->fixedStep;
  if (dt <= 0.0f) {
    const int64_t now = PhFrameStamp::now();
    dt = _impl->lastNs
             ? std::min(static_cast<float>(now - _impl->lastNs) / 1e9f,
                        kLongestStep)
             : 0.0f;
    _impl->lastNs = now;
  }
  _impl->tracker.setOptions(_impl->options);
  const std::vector<PhTrackedDetection> &tracks =
      _impl->tracker.update(detections, dt, features);

  std::vector<float> values;
  values.reserve(tracks.size() * kColumns);
  std::set<int> present;
  for (const PhTrackedDetection &t : tracks) {
    present.insert(t.id);
    if (!_impl->known.contains(t.id))
      _impl->news.emplace_back(t.id, true);
    values.insert(values.end(),
                  {static_cast<float>(t.id), t.x, t.y, t.width, t.height,
                   t.score, static_cast<float>(t.label), t.labelShare,
                   t.velocity.x(), t.velocity.y(), t.seen ? 1.0f : 0.0f,
                   static_cast<float>(t.hits), static_cast<float>(t.foundAs)});
  }
  std::vector<int> gone;
  std::ranges::set_difference(_impl->known, present, std::back_inserter(gone));
  for (const int id : gone)
    _impl->news.emplace_back(id, false);
  _impl->known = std::move(present);

  const auto count = static_cast<int64_t>(tracks.size());
  findOutput("tracks")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, kColumns}, values.data()))
            : PhVariant());
  findOutput("count")->setValue(static_cast<double>(count));

  if (const auto picture = findInput("image")->value().getAs<PhImage>()) {
    auto shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
    if (shown) {
      const int w = shown->width(), h = shown->height();
      const PhImagePainter paint{shown->data(), w, h};
      for (const PhTrackedDetection &t : tracks) {
        const float x0 = std::clamp(t.x, 0.0f, static_cast<float>(w - 1));
        const float y0 = std::clamp(t.y, 0.0f, static_cast<float>(h - 1));
        const float x1 =
            std::clamp(t.x + t.width, 0.0f, static_cast<float>(w - 1));
        const float y1 =
            std::clamp(t.y + t.height, 0.0f, static_cast<float>(h - 1));
        const auto colour = colourOf(t.id);
        // Solid while seen; only its corners while it is expected.
        if (t.seen) {
          paint.line(x0, y0, x1, y0, 2, colour);
          paint.line(x1, y0, x1, y1, 2, colour);
          paint.line(x1, y1, x0, y1, 2, colour);
          paint.line(x0, y1, x0, y0, 2, colour);
        } else {
          const float cw = 0.2f * (x1 - x0), ch = 0.2f * (y1 - y0);
          for (const auto &[cx, cy, sx, sy] :
               {std::array{x0, y0, 1.0f, 1.0f}, std::array{x1, y0, -1.0f, 1.0f},
                std::array{x1, y1, -1.0f, -1.0f},
                std::array{x0, y1, 1.0f, -1.0f}}) {
            paint.line(cx, cy, cx + sx * cw, cy, 1, colour);
            paint.line(cx, cy, cx, cy + sy * ch, 1, colour);
          }
        }
        paint.cross(0.5f * (x0 + x1), y1, 3, colour);
      }
      findOutput("image")->setValue(PhVariant(shown));
    }
  }

  trigger("stepped");
  if (!_impl->news.empty()) {
    const auto [id, came] = _impl->news.front();
    _impl->news.pop_front();
    findOutput("id")->setValue(static_cast<double>(id));
    trigger(came ? "appeared" : "disappeared");
  }
}

PH_REGISTRATION {
  PhEnum<PhDetectionTrackerMethod>("DetectionTrackerMethod")
      .module("SceneGraph")
      .value("ByteTrack", PhDetectionTrackerMethod::ByteTrack)
      .value("OC-SORT", PhDetectionTrackerMethod::OcSort)
      .value("BoT-SORT", PhDetectionTrackerMethod::BotSort);

  PhType<PhTrackDetectionsNode>("TrackDetectionsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Track Detections"))
      .property("method", &PhTrackDetectionsNode::getMethod,
                &PhTrackDetectionsNode::setMethod)
      .meta(PhMeta::Description,
            "ByteTrack: overlap, the unsure detections carrying tracks on. "
            "OC-SORT: overlap and the way each was going, re-found where it "
            "was lost; for things hidden a while or turning. BoT-SORT: "
            "ByteTrack with appearance, when features come in.")
      .property("highScore", &PhTrackDetectionsNode::getHighScore,
                &PhTrackDetectionsNode::setHighScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Detections at least this sure are matched first; less sure "
            "(down to Low Score) only carry on what is already followed.")
      .property("lowScore", &PhTrackDetectionsNode::getLowScore,
                &PhTrackDetectionsNode::setLowScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Less sure than this is not used at all.")
      .property("newTrackScore", &PhTrackDetectionsNode::getNewTrackScore,
                &PhTrackDetectionsNode::setNewTrackScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "A detection left over at least this sure starts a track.")
      .property("matchOverlap", &PhTrackDetectionsNode::getMatchOverlap,
                &PhTrackDetectionsNode::setMatchOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The least overlap (intersection over union; times the score for "
            "ByteTrack and BoT-SORT) a sure detection may be matched with.")
      .property("lowMatchOverlap", &PhTrackDetectionsNode::getLowMatchOverlap,
                &PhTrackDetectionsNode::setLowMatchOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The least overlap an unsure detection may be matched with.")
      .property("confirmHits", &PhTrackDetectionsNode::getConfirmHits,
                &PhTrackDetectionsNode::setConfirmHits)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Detections in a row before a track counts and gets its id.")
      .property("lostTime", &PhTrackDetectionsNode::getLostTime,
                &PhTrackDetectionsNode::setLostTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds a track goes on being expected with nothing found of "
            "it.")
      .property("frameRate", &PhTrackDetectionsNode::getFrameRate,
                &PhTrackDetectionsNode::setFrameRate)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "The pictures a second the motion model is tuned for (the "
            "methods' own: 30). Steps of other lengths are scaled to it.")
      .property("inertia", &PhTrackDetectionsNode::getInertia,
                &PhTrackDetectionsNode::setInertia)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "OC-SORT: how much agreeing with the way it was going weighs "
            "against overlap.")
      .property("appearanceDistance",
                &PhTrackDetectionsNode::getAppearanceDistance,
                &PhTrackDetectionsNode::setAppearanceDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "BoT-SORT: features farther apart than this (cosine distance, "
            "halved) do not look alike.")
      .property("fixedStep", &PhTrackDetectionsNode::getFixedStep,
                &PhTrackDetectionsNode::setFixedStep)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds each step stands for; 0 takes them from the clock. A "
            "video read faster than it plays wants its frame time here.");
}
