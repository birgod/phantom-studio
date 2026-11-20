#include "scene/2d/components/PhDetectionTrackerComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhStrokeText.hpp"
#include "cv/PhClassNames.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhObjectDetectorComponent2d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace {

// A gap longer than this is the stream having stopped, not how things move.
constexpr double kLongestStep = 1.0;
// How tall a track's label is on screen.
constexpr float kLabelPixels = 13.0f;

// Golden-ratio hues: neighbouring ids far apart.
PhColor idColor(int id) {
  const float hue = std::fmod(static_cast<float>(id) * 0.618034f, 1.0f) * 6.0f;
  const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
  const int sector = std::clamp(static_cast<int>(hue), 0, 5);
  const float r[] = {1, x, 0, 0, x, 1};
  const float g[] = {x, 1, 1, x, 0, 0};
  const float b[] = {0, 0, x, 1, 1, x};
  return {0.2f + 0.8f * r[sector], 0.2f + 0.8f * g[sector],
          0.2f + 0.8f * b[sector], 1.0f};
}

// The classes' names of what the detector found; none (COCO's) without one.
const std::vector<std::string> &
namesOf(const PhObjectDetectorComponent2d *found) {
  static const std::vector<std::string> kNone;
  return found ? found->classNames() : kNone;
}

} // namespace

struct PhDetectionTrackerComponent2d::Impl {
  PhDetectionTrackerOptions options;
  PhDetectionTracker tracker;
  bool showTracks = true;
  bool showLabels = true;
  float fixedStep = 0.0f;
  int seenFrames = -1;
  double lastTime = 0.0;
  int steps = 0;
};

PhDetectionTrackerComponent2d::PhDetectionTrackerComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhDetectionTrackerComponent2d::~PhDetectionTrackerComponent2d() = default;

PhDetectionTrackerMethod PhDetectionTrackerComponent2d::getMethod() const {
  return _impl->options.method;
}
void PhDetectionTrackerComponent2d::setMethod(PhDetectionTrackerMethod method) {
  if (_impl->options.method == method)
    return;
  _impl->options.method = method;
  notifyPropertyChanged("method");
}

#define PH_TRACKER_FIELD(Type, Getter, Setter, member, name, limit)            \
  Type PhDetectionTrackerComponent2d::Getter() const {                         \
    return _impl->options.member;                                              \
  }                                                                            \
  void PhDetectionTrackerComponent2d::Setter(Type value) {                     \
    value = limit;                                                             \
    if (_impl->options.member == value)                                        \
      return;                                                                  \
    _impl->options.member = value;                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_TRACKER_FIELD(float, getHighScore, setHighScore, highScore, "highScore",
                 std::clamp(value, 0.0f, 1.0f))
PH_TRACKER_FIELD(float, getLowScore, setLowScore, lowScore, "lowScore",
                 std::clamp(value, 0.0f, 1.0f))
PH_TRACKER_FIELD(float, getNewTrackScore, setNewTrackScore, newTrackScore,
                 "newTrackScore", std::clamp(value, 0.0f, 1.0f))
PH_TRACKER_FIELD(float, getMatchOverlap, setMatchOverlap, matchOverlap,
                 "matchOverlap", std::clamp(value, 0.0f, 1.0f))
PH_TRACKER_FIELD(float, getLowMatchOverlap, setLowMatchOverlap,
                 lowMatchOverlap, "lowMatchOverlap",
                 std::clamp(value, 0.0f, 1.0f))
PH_TRACKER_FIELD(int, getConfirmHits, setConfirmHits, confirmHits,
                 "confirmHits", std::max(value, 1))
PH_TRACKER_FIELD(float, getLostTime, setLostTime, lostTime, "lostTime",
                 std::max(value, 0.0f))
PH_TRACKER_FIELD(float, getFrameRate, setFrameRate, frameRate, "frameRate",
                 std::max(value, 1.0f))
PH_TRACKER_FIELD(float, getInertia, setInertia, inertia, "inertia",
                 std::max(value, 0.0f))
#undef PH_TRACKER_FIELD

float PhDetectionTrackerComponent2d::getFixedStep() const {
  return _impl->fixedStep;
}
void PhDetectionTrackerComponent2d::setFixedStep(float seconds) {
  seconds = std::max(seconds, 0.0f);
  if (_impl->fixedStep == seconds)
    return;
  _impl->fixedStep = seconds;
  notifyPropertyChanged("fixedStep");
}

bool PhDetectionTrackerComponent2d::getShowTracks() const {
  return _impl->showTracks;
}
void PhDetectionTrackerComponent2d::setShowTracks(bool show) {
  if (_impl->showTracks == show)
    return;
  _impl->showTracks = show;
  notifyPropertyChanged("showTracks");
}

bool PhDetectionTrackerComponent2d::getShowLabels() const {
  return _impl->showLabels;
}
void PhDetectionTrackerComponent2d::setShowLabels(bool show) {
  if (_impl->showLabels == show)
    return;
  _impl->showLabels = show;
  notifyPropertyChanged("showLabels");
}

const std::vector<PhTrackedDetection> &
PhDetectionTrackerComponent2d::tracks() const {
  return _impl->tracker.tracks();
}

int PhDetectionTrackerComponent2d::getSteps() const { return _impl->steps; }

int PhDetectionTrackerComponent2d::getCount() const {
  return static_cast<int>(tracks().size());
}

std::string PhDetectionTrackerComponent2d::getSummary() const {
  std::string summary;
  for (const PhTrackedDetection &t : tracks()) {
    if (!summary.empty())
      summary += ", ";
    summary += std::format("#{} {}", t.id, phClassName(namesOf(detector()), t.label));
  }
  return summary;
}

void PhDetectionTrackerComponent2d::reset() {
  _impl->tracker.reset();
  _impl->lastTime = 0.0;
  _impl->steps = 0;
  notifyPropertyChanged("count");
  notifyPropertyChanged("summary");
}

PhObjectDetectorComponent2d *PhDetectionTrackerComponent2d::detector() const {
  auto *node = getNode();
  return node ? node->getEnabledComponent<PhObjectDetectorComponent2d>()
              : nullptr;
}

void PhDetectionTrackerComponent2d::onStart() {
  PhComponent2d::onStart();
  reset();
}

void PhDetectionTrackerComponent2d::onUnload() {
  PhComponent2d::onUnload();
  _impl->tracker.reset();
  _impl->seenFrames = -1;
  _impl->steps = 0;
}

void PhDetectionTrackerComponent2d::onUpdateContent() {
  auto *found = detector();
  if (!found)
    return;
  const int frames = found->getFramesDetected();
  if (frames == _impl->seenFrames)
    return;
  _impl->seenFrames = frames;

  const double time = found->pictureTime();
  double dt = _impl->fixedStep;
  if (dt <= 0.0)
    dt = _impl->lastTime > 0.0
             ? std::clamp(time - _impl->lastTime, 0.0, kLongestStep)
             : 0.0;
  _impl->lastTime = time;
  const std::vector<PhDetection> detections = found->detections();
  _impl->tracker.setOptions(_impl->options);
  _impl->tracker.update(detections, static_cast<float>(dt));
  ++_impl->steps;
  notifyPropertyChanged("count");
  notifyPropertyChanged("summary");
}

void PhDetectionTrackerComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *found = detector();
  if (!_impl->showTracks || !found)
    return;
  const auto at = [&](float x, float y) {
    const PhVector2f w = found->pixelToWorld({x, y});
    return PhVector3f(w.x(), w.y(), 0.0f);
  };
  for (const PhTrackedDetection &t : tracks()) {
    const PhColor color = idColor(t.id);
    const float x0 = t.x, y0 = t.y, x1 = t.x + t.width, y1 = t.y + t.height;
    if (t.seen) {
      const PhVector3f points[5] = {at(x0, y0), at(x1, y0), at(x1, y1),
                                    at(x0, y1), at(x0, y0)};
      context.batch.addPolyline(points, 5, 2.0f, color);
    } else {
      // Only its corners while it is expected.
      const float cw = 0.2f * t.width, ch = 0.2f * t.height;
      for (const auto &[cx, cy, sx, sy] :
           {std::array{x0, y0, 1.0f, 1.0f}, std::array{x1, y0, -1.0f, 1.0f},
            std::array{x1, y1, -1.0f, -1.0f}, std::array{x0, y1, 1.0f, -1.0f}}) {
        context.batch.addLine(at(cx, cy), at(cx + sx * cw, cy), 1.0f, color);
        context.batch.addLine(at(cx, cy), at(cx, cy + sy * ch), 1.0f, color);
      }
    }
    // Where it is counted from: the middle of its bottom.
    const float mx = 0.5f * (x0 + x1);
    const float arm = std::max(3.0f, 0.05f * t.width);
    context.batch.addLine(at(mx - arm, y1), at(mx + arm, y1), 2.0f, color);
    context.batch.addLine(at(mx, y1 - arm), at(mx, y1 + arm), 2.0f, color);
    if (_impl->showLabels) {
      const PhVector3f corner = at(x0, y1);
      // Dimmer while it is only expected.
      PhColor shown = color;
      if (!t.seen)
        shown = PhColor(0.6f * color.r, 0.6f * color.g, 0.6f * color.b, 1.0f);
      phAddStrokeLabel2d(context.batch, PhVector2f(corner.x(), corner.y()),
                         std::format("#{} {}", t.id, phClassName(namesOf(detector()), t.label)),
                         kLabelPixels, context.worldPerPixel, shown,
                         /*below=*/true);
    }
  }
}

PH_REGISTRATION {
  PhType<PhDetectionTrackerComponent2d>("DetectionTrackerComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::RequiresComponents, "ObjectDetectorComponent2d")
      .type_meta(PhMeta::Description,
                 "Keeps an id on each thing the Object Detector on this node "
                 "finds, picture after picture (ByteTrack, OC-SORT, "
                 "BoT-SORT)")
      .property("method", &PhDetectionTrackerComponent2d::getMethod,
                &PhDetectionTrackerComponent2d::setMethod)
      .meta(PhMeta::Description,
            "ByteTrack: overlap, the unsure detections carrying tracks on. "
            "OC-SORT: overlap and the way each was going, re-found where it "
            "was lost; for things hidden a while or turning. BoT-SORT: "
            "ByteTrack's matching with another motion model")
      .property("highScore", &PhDetectionTrackerComponent2d::getHighScore,
                &PhDetectionTrackerComponent2d::setHighScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Detections at least this sure are matched first; less sure "
            "(down to Low Score) only carry on what is already followed")
      .property("lowScore", &PhDetectionTrackerComponent2d::getLowScore,
                &PhDetectionTrackerComponent2d::setLowScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Less sure than this is not used at all")
      .property("newTrackScore",
                &PhDetectionTrackerComponent2d::getNewTrackScore,
                &PhDetectionTrackerComponent2d::setNewTrackScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "A detection left over at least this sure starts a track")
      .property("matchOverlap", &PhDetectionTrackerComponent2d::getMatchOverlap,
                &PhDetectionTrackerComponent2d::setMatchOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The least overlap a sure detection may be matched with")
      .property("lowMatchOverlap",
                &PhDetectionTrackerComponent2d::getLowMatchOverlap,
                &PhDetectionTrackerComponent2d::setLowMatchOverlap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The least overlap an unsure detection may be matched with")
      .property("confirmHits", &PhDetectionTrackerComponent2d::getConfirmHits,
                &PhDetectionTrackerComponent2d::setConfirmHits)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Detections in a row before a track counts and gets its id")
      .property("lostTime", &PhDetectionTrackerComponent2d::getLostTime,
                &PhDetectionTrackerComponent2d::setLostTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds a track goes on being expected with nothing found of it")
      .property("frameRate", &PhDetectionTrackerComponent2d::getFrameRate,
                &PhDetectionTrackerComponent2d::setFrameRate)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "The pictures a second the motion model is tuned for (the "
            "methods' own: 30). Steps of other lengths are scaled to it")
      .property("inertia", &PhDetectionTrackerComponent2d::getInertia,
                &PhDetectionTrackerComponent2d::setInertia)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "OC-SORT: how much agreeing with the way it was going weighs "
            "against overlap")
      .property("fixedStep", &PhDetectionTrackerComponent2d::getFixedStep,
                &PhDetectionTrackerComponent2d::setFixedStep)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds each picture stands for; 0 takes them from when the "
            "pictures were taken. A movie read faster than it plays wants "
            "its frame time here")
      .property("showTracks", &PhDetectionTrackerComponent2d::getShowTracks,
                &PhDetectionTrackerComponent2d::setShowTracks)
      .meta(PhMeta::Description, "Draw the tracks over the editor's view")
      .property("showLabels", &PhDetectionTrackerComponent2d::getShowLabels,
                &PhDetectionTrackerComponent2d::setShowLabels)
      .meta(PhMeta::Description,
            "Write each track's id and class under its box (\"#3 car\")")
      .readonly_property("count", &PhDetectionTrackerComponent2d::getCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("summary", &PhDetectionTrackerComponent2d::getSummary)
      .meta(PhMeta::Transient, true)
      .readonly_property("steps", &PhDetectionTrackerComponent2d::getSteps)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("reset", &PhDetectionTrackerComponent2d::reset)
      .meta(PhMeta::Description, "Forget every track");
}
