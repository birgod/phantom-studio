#include "scene/2d/components/PhDetectionTrackerComponent2d.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhLineCounting.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhStrokeText.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhCountingLineComponent2d.hpp"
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

  bool drawPicture = false;
  // Painted when asked for, once a step: the stream reads it every frame.
  std::shared_ptr<PhImage> picture;
  int paintedSteps = -1;
  int paintedCrossings = -1;
};

namespace {

PhImagePainter::Colour bytesOf(const PhColor &c) {
  const auto b = [](float v) {
    return static_cast<uint8_t>(
        std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
  };
  return {b(c.r), b(c.g), b(c.b)};
}

// The Counting Lines under `node` (and on it) that count `tracker`'s tracks.
void linesUnder(PhNode2d *node, const PhDetectionTrackerComponent2d *tracker,
                std::vector<PhCountingLineComponent2d *> &lines) {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (auto *line = node->getEnabledComponent<PhCountingLineComponent2d>();
      line && line->tracker() == tracker)
    lines.push_back(line);
  for (auto *child : node->getChildren())
    linesUnder(child, tracker, lines);
}

// Where down its box a track is counted from by `lines` (their anchors, each
// once), so its mark is where crossing the line is judged; the counter's own
// (its bottom) with no line.
std::vector<float>
anchorsOf(const std::vector<PhCountingLineComponent2d *> &lines) {
  std::vector<float> anchors;
  for (const auto *line : lines) {
    const float anchor = line->getAnchor();
    if (std::ranges::none_of(
            anchors, [&](float a) { return std::fabs(a - anchor) < 1e-3f; }))
      anchors.push_back(anchor);
  }
  if (anchors.empty())
    anchors.push_back(PhLineCounterOptions{}.anchor);
  return anchors;
}

} // namespace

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
PH_TRACKER_FIELD(float, getLowMatchOverlap, setLowMatchOverlap, lowMatchOverlap,
                 "lowMatchOverlap", std::clamp(value, 0.0f, 1.0f))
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

bool PhDetectionTrackerComponent2d::getDrawPicture() const {
  return _impl->drawPicture;
}
void PhDetectionTrackerComponent2d::setDrawPicture(bool draw) {
  if (_impl->drawPicture == draw)
    return;
  _impl->drawPicture = draw;
  _impl->picture.reset();
  _impl->paintedSteps = -1;
  notifyPropertyChanged("drawPicture");
  notifyPropertyChanged("picture");
}

std::shared_ptr<PhImage> PhDetectionTrackerComponent2d::getPicture() const {
  Impl &impl = *_impl;
  auto *found = detector();
  if (!impl.drawPicture || !found)
    return nullptr;
  std::vector<PhCountingLineComponent2d *> lines;
  linesUnder(getNode(), this, lines);
  int crossings = 0;
  for (const auto *line : lines)
    crossings += line->getCrossings();
  if (impl.picture && impl.paintedSteps == impl.steps &&
      impl.paintedCrossings == crossings)
    return impl.picture;

  const auto source = found->picture();
  if (!source)
    return nullptr;
  auto shown = PhImageOps::convert(*source, PhPixelFormat::RGBA8);
  if (!shown)
    return nullptr;
  const int w = shown->width(), h = shown->height();
  const PhImagePainter paint{shown->data(), w, h};
  // Marks as thick and labels as tall for 1080 lines as for 480.
  const int thick = std::max(1, static_cast<int>(std::lround(h / 360.0f)));
  const float text = std::max(12.0f, h / 34.0f);

  // The part looked at again.
  if (const PhVector2f a = found->getFocusMin(), b = found->getFocusMax();
      a != b) {
    const float x0 = std::clamp(std::min(a.x(), b.x()), 0.0f, 1.0f) * (w - 1);
    const float y0 = std::clamp(std::min(a.y(), b.y()), 0.0f, 1.0f) * (h - 1);
    const float x1 = std::clamp(std::max(a.x(), b.x()), 0.0f, 1.0f) * (w - 1);
    const float y1 = std::clamp(std::max(a.y(), b.y()), 0.0f, 1.0f) * (h - 1);
    const PhImagePainter::Colour grey{170, 170, 170};
    paint.line(x0, y0, x1, y0, 1, grey);
    paint.line(x1, y0, x1, y1, 1, grey);
    paint.line(x1, y1, x0, y1, 1, grey);
    paint.line(x0, y1, x0, y0, 1, grey);
  }

  for (const PhCountingLineComponent2d *line : lines) {
    const auto [start, end] = line->pixelLine();
    const PhVector2f d = end - start;
    const float length = std::hypot(d.x(), d.y());
    paint.line(start.x(), start.y(), end.x(), end.y(), thick + 1,
               {255, 230, 0});
    if (length <= 0.0f)
      continue;
    // Forward is to the right of start -> end, y down: d turned clockwise.
    const PhVector2f n(-d.y() / length, d.x() / length);
    for (const float k : {line->getMargin(), -line->getMargin()}) {
      const PhVector2f a = start + k * n, b = end + k * n;
      paint.line(a.x(), a.y(), b.x(), b.y(), 1, {160, 140, 0});
    }
    const PhVector2f mid = start + 0.5f * d;
    const PhVector2f tip = mid + 2.5f * text * n;
    const PhVector2f along = d / length;
    paint.line(mid.x(), mid.y(), tip.x(), tip.y(), thick + 1, {0, 255, 120});
    for (const float k : {1.0f, -1.0f}) {
      const PhVector2f barb = tip - 0.7f * text * n + k * 0.5f * text * along;
      paint.line(tip.x(), tip.y(), barb.x(), barb.y(), thick + 1,
                 {0, 255, 120});
    }
    // Its counts beside the arrow.
    phPaintStrokeLabel(paint, mid.x() + 0.5f * text, mid.y(),
                       std::format("{} {} {} {}", line->getForwardName(),
                                   line->getForwardCount(),
                                   line->getBackwardName(),
                                   line->getBackwardCount()),
                       text, {255, 230, 0});
  }

  const auto &names = namesOf(found);
  const std::vector<float> anchors = anchorsOf(lines);
  for (const PhTrackedDetection &t : tracks()) {
    const auto colour = bytesOf(idColor(t.id));
    const float x0 = std::clamp(t.x, 0.0f, static_cast<float>(w - 1));
    const float y0 = std::clamp(t.y, 0.0f, static_cast<float>(h - 1));
    const float x1 = std::clamp(t.x + t.width, 0.0f, static_cast<float>(w - 1));
    const float y1 =
        std::clamp(t.y + t.height, 0.0f, static_cast<float>(h - 1));
    if (t.seen) {
      paint.line(x0, y0, x1, y0, thick, colour);
      paint.line(x1, y0, x1, y1, thick, colour);
      paint.line(x1, y1, x0, y1, thick, colour);
      paint.line(x0, y1, x0, y0, thick, colour);
    } else {
      const float cw = 0.2f * (x1 - x0), ch = 0.2f * (y1 - y0);
      for (const auto &[cx, cy, sx, sy] :
           {std::array{x0, y0, 1.0f, 1.0f}, std::array{x1, y0, -1.0f, 1.0f},
            std::array{x1, y1, -1.0f, -1.0f},
            std::array{x0, y1, 1.0f, -1.0f}}) {
        paint.line(cx, cy, cx + sx * cw, cy, thick, colour);
        paint.line(cx, cy, cx, cy + sy * ch, thick, colour);
      }
    }
    // Where it is counted from.
    for (const float anchor : anchors)
      paint.cross(
          0.5f * (x0 + x1),
          std::clamp(t.y + anchor * t.height, 0.0f, static_cast<float>(h - 1)),
          2 + thick * 2, colour);
    phPaintStrokeLabel(paint, x0, y1 + thick,
                       std::format("#{} {}", t.id, phClassName(names, t.label)),
                       text, colour);
  }

  impl.picture = std::move(shown);
  impl.paintedSteps = impl.steps;
  impl.paintedCrossings = crossings;
  return impl.picture;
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
    summary +=
        std::format("#{} {}", t.id, phClassName(namesOf(detector()), t.label));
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
  // ⚠️ Said, or a scene's published copy of it -- what a graph reads -- keeps
  // the first picture for ever.
  if (_impl->drawPicture)
    notifyPropertyChanged("picture");
}

void PhDetectionTrackerComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *found = detector();
  if (!_impl->showTracks || !found)
    return;
  const auto at = [&](float x, float y) {
    const PhVector2f w = found->pixelToWorld({x, y});
    return PhVector3f(w.x(), w.y(), 0.0f);
  };
  std::vector<PhCountingLineComponent2d *> lines;
  linesUnder(getNode(), this, lines);
  const std::vector<float> anchors = anchorsOf(lines);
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
            std::array{x1, y1, -1.0f, -1.0f},
            std::array{x0, y1, 1.0f, -1.0f}}) {
        context.batch.addLine(at(cx, cy), at(cx + sx * cw, cy), 1.0f, color);
        context.batch.addLine(at(cx, cy), at(cx, cy + sy * ch), 1.0f, color);
      }
    }
    // Where it is counted from: across its middle, as far down as the lines'
    // anchor.
    const float mx = 0.5f * (x0 + x1);
    const float arm = std::max(3.0f, 0.05f * t.width);
    for (const float anchor : anchors) {
      const float my = y0 + anchor * t.height;
      context.batch.addLine(at(mx - arm, my), at(mx + arm, my), 2.0f, color);
      context.batch.addLine(at(mx, my - arm), at(mx, my + arm), 2.0f, color);
    }
    if (_impl->showLabels) {
      const PhVector3f corner = at(x0, y1);
      // Dimmer while it is only expected.
      PhColor shown = color;
      if (!t.seen)
        shown = PhColor(0.6f * color.r, 0.6f * color.g, 0.6f * color.b, 1.0f);
      phAddStrokeLabel2d(context.batch, PhVector2f(corner.x(), corner.y()),
                         std::format("#{} {}", t.id,
                                     phClassName(namesOf(detector()), t.label)),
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
      .property("drawPicture", &PhDetectionTrackerComponent2d::getDrawPicture,
                &PhDetectionTrackerComponent2d::setDrawPicture)
      .meta(PhMeta::Description,
            "Paint Picture: the detector's picture with the tracks, the "
            "Counting Lines and their counts on it, once a step -- for a "
            "stream (MJPEG Server) to show")
      .readonly_property("picture", &PhDetectionTrackerComponent2d::getPicture)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The detector's picture with what is followed and counted painted "
            "on it, while Draw Picture is on")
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
