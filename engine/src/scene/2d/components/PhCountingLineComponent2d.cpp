#include "scene/2d/components/PhCountingLineComponent2d.hpp"

#include "cv/PhClassNames.hpp"
#include "cv/PhObjectDetection.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/components/PhDetectionTrackerComponent2d.hpp"
#include "scene/2d/components/PhObjectDetectorComponent2d.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <format>
#include <tuple>

namespace {

PhVector2f transformed(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

PhVector3f at(const PhVector2f &p) { return {p.x(), p.y(), 0.0f}; }

// How many crossings are remembered for a graph to pick up: more than can
// happen between two of its frames.
constexpr size_t kRecent = 32;

} // namespace

struct PhCountingLineComponent2d::Impl {
  float length = 4.0f;
  PhLineCounterOptions options;
  std::string forwardName = "enter";
  std::string backwardName = "exit";

  PhLineCounter counter;
  int seenSteps = -1;
  int crossings = 0;
  int lastId = -1;
  std::string lastLabel;
  std::string lastEvent;
  // The last counted crossings, a line each (getRecentCrossings).
  std::deque<std::string> recent;
  std::string recentText;

  void remember(const std::string &line) {
    recent.push_back(line);
    while (recent.size() > kRecent)
      recent.pop_front();
    recentText.clear();
    for (const auto &r : recent)
      recentText += r + "\n";
  }
};

PhCountingLineComponent2d::PhCountingLineComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhCountingLineComponent2d::~PhCountingLineComponent2d() = default;

float PhCountingLineComponent2d::getLength() const { return _impl->length; }
void PhCountingLineComponent2d::setLength(float length) {
  length = std::max(length, 0.0f);
  if (_impl->length == length)
    return;
  _impl->length = length;
  notifyPropertyChanged("length");
}

#define PH_LINE_FIELD(Type, Getter, Setter, member, name, limit)               \
  Type PhCountingLineComponent2d::Getter() const {                             \
    return _impl->options.member;                                              \
  }                                                                            \
  void PhCountingLineComponent2d::Setter(Type value) {                         \
    value = limit;                                                             \
    if (_impl->options.member == value)                                        \
      return;                                                                  \
    _impl->options.member = value;                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_LINE_FIELD(float, getAnchor, setAnchor, anchor, "anchor",
              std::clamp(value, 0.0f, 1.0f))
PH_LINE_FIELD(float, getMargin, setMargin, margin, "margin",
              std::max(value, 0.0f))
PH_LINE_FIELD(int, getMinHits, setMinHits, minHits, "minHits",
              std::max(value, 1))
PH_LINE_FIELD(float, getMinShare, setMinShare, minShare, "minShare",
              std::clamp(value, 0.0f, 1.0f))
#undef PH_LINE_FIELD

const std::string &PhCountingLineComponent2d::getClasses() const {
  return _impl->options.classes;
}
void PhCountingLineComponent2d::setClasses(const std::string &classes) {
  if (_impl->options.classes == classes)
    return;
  _impl->options.classes = classes;
  notifyPropertyChanged("classes");
}
const std::string &PhCountingLineComponent2d::getForwardName() const {
  return _impl->forwardName;
}
void PhCountingLineComponent2d::setForwardName(const std::string &name) {
  if (_impl->forwardName == name)
    return;
  _impl->forwardName = name;
  notifyPropertyChanged("forwardName");
}
const std::string &PhCountingLineComponent2d::getBackwardName() const {
  return _impl->backwardName;
}
void PhCountingLineComponent2d::setBackwardName(const std::string &name) {
  if (_impl->backwardName == name)
    return;
  _impl->backwardName = name;
  notifyPropertyChanged("backwardName");
}

int PhCountingLineComponent2d::getForwardCount() const {
  return _impl->counter.forwardCount();
}
int PhCountingLineComponent2d::getBackwardCount() const {
  return _impl->counter.backwardCount();
}
int PhCountingLineComponent2d::getNet() const {
  return getForwardCount() - getBackwardCount();
}
int PhCountingLineComponent2d::getCrossings() const {
  return _impl->crossings;
}
int PhCountingLineComponent2d::getLastId() const { return _impl->lastId; }
const std::string &PhCountingLineComponent2d::getLastLabel() const {
  return _impl->lastLabel;
}
const std::string &PhCountingLineComponent2d::getLastEvent() const {
  return _impl->lastEvent;
}

std::string PhCountingLineComponent2d::getSummary() const {
  std::string summary;
  for (const auto &[label, counts] : _impl->counter.tally()) {
    if (!summary.empty())
      summary += ", ";
    summary += phClassName(_impl->counter.options().names, label) + " " +
               _impl->forwardName +
               " " + std::to_string(counts.first) + " " +
               _impl->backwardName + " " + std::to_string(counts.second);
  }
  return summary;
}

const std::string &PhCountingLineComponent2d::getRecentCrossings() const {
  return _impl->recentText;
}

const std::map<int, std::pair<int, int>> &
PhCountingLineComponent2d::tally() const {
  return _impl->counter.tally();
}

void PhCountingLineComponent2d::resetCounts() {
  _impl->counter.resetCounts();
  _impl->crossings = 0;
  _impl->lastId = -1;
  _impl->lastLabel.clear();
  _impl->lastEvent.clear();
  _impl->recent.clear();
  _impl->recentText.clear();
  for (const char *name : {"forwardCount", "backwardCount", "net", "crossings",
                           "lastId", "lastLabel", "lastEvent", "summary",
                           "recentCrossings"})
    notifyPropertyChanged(name);
}

PhDetectionTrackerComponent2d *PhCountingLineComponent2d::tracker() const {
  for (PhNode2d *node = getNode(); node; node = node->getParent())
    if (auto *found = node->getEnabledComponent<PhDetectionTrackerComponent2d>())
      return found;
  return nullptr;
}

std::pair<PhVector2f, PhVector2f> PhCountingLineComponent2d::pixelLine() const {
  auto *node = getNode();
  auto *follows = tracker();
  auto *detector = follows ? follows->detector() : nullptr;
  if (!node || !detector)
    return {PhVector2f(0.0f, 0.0f), PhVector2f(0.0f, 0.0f)};
  const PhMatrix4f world = node->getWorldMatrix();
  const float half = 0.5f * _impl->length;
  const PhVector2f a =
      detector->worldToPixel(transformed(world, PhVector2f(-half, 0.0f)));
  const PhVector2f b =
      detector->worldToPixel(transformed(world, PhVector2f(half, 0.0f)));
  const PhVector2f ahead =
      detector->worldToPixel(transformed(world, PhVector2f(0.0f, 1.0f)));
  // Forward is to the right of start -> end: towards the node's +y,
  // whichever way the picture is turned or mirrored.
  if (PhLineCounter::place(a, b, ahead).first >= 0.0f)
    return {a, b};
  return {b, a};
}

void PhCountingLineComponent2d::onStart() {
  PhComponent2d::onStart();
  _impl->counter.reset();
  _impl->seenSteps = -1;
  resetCounts();
}

void PhCountingLineComponent2d::onUpdateContent() {
  auto *follows = tracker();
  if (!follows)
    return;
  const int steps = follows->getSteps();
  if (steps == _impl->seenSteps)
    return;
  _impl->seenSteps = steps;

  PhLineCounterOptions options = _impl->options;
  std::tie(options.start, options.end) = pixelLine();
  if (auto *found = follows->detector())
    options.names = found->classNames();
  _impl->counter.setOptions(options);
  const auto &crossed = _impl->counter.update(follows->tracks());
  bool counted = false;
  for (const PhLineCrossing &c : crossed) {
    if (!c.counts)
      continue;
    counted = true;
    ++_impl->crossings;
    _impl->lastId = c.id;
    _impl->lastLabel = phClassName(options.names, c.label);
    _impl->lastEvent = c.forward ? _impl->forwardName : _impl->backwardName;
    _impl->remember(std::format("{}\t{}\t{}\t{}", _impl->crossings,
                                _impl->lastEvent, _impl->lastLabel, c.id));
  }
  if (counted)
    for (const char *name :
         {"forwardCount", "backwardCount", "net", "crossings", "lastId",
          "lastLabel", "lastEvent", "recentCrossings"})
      notifyPropertyChanged(name);
  if (!crossed.empty())
    notifyPropertyChanged("summary");
}

std::optional<PhRectf> PhCountingLineComponent2d::localBounds() const {
  // Thin, so a click on the line picks it.
  const float half = 0.5f * _impl->length;
  const float depth = std::max(0.02f * _impl->length, 0.05f);
  return PhRectf(-half, -depth, 2.0f * half, 2.0f * depth);
}

void PhCountingLineComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *node = getNode();
  if (!node)
    return;
  const PhMatrix4f world = node->getWorldMatrix();
  const float half = 0.5f * _impl->length;
  const PhVector2f a = transformed(world, PhVector2f(-half, 0.0f));
  const PhVector2f b = transformed(world, PhVector2f(half, 0.0f));
  const PhVector2f d = b - a;
  const float length = std::hypot(d.x(), d.y());
  const PhColor line{1.0f, 0.9f, 0.0f, 1.0f};
  context.batch.addLine(at(a), at(b), context.selected ? 3.0f : 2.0f, line);
  if (length <= 0.0f)
    return;
  // The node's +y, the forward way, in the world.
  PhVector2f up = transformed(world, PhVector2f(0.0f, 1.0f)) -
                  transformed(world, PhVector2f(0.0f, 0.0f));
  if (const float n = std::hypot(up.x(), up.y()); n > 0.0f)
    up /= n;

  // The margin either side, as long as the picture's pixels make it.
  auto *follows = tracker();
  auto *detector = follows ? follows->detector() : nullptr;
  if (detector && _impl->options.margin > 0.0f) {
    const PhVector2f mid = a + 0.5f * d;
    const float offset = _impl->options.margin *
                         detector->worldPerPixel(detector->worldToPixel(mid));
    const PhColor dim{0.65f, 0.55f, 0.0f, 1.0f};
    for (const float k : {offset, -offset})
      context.batch.addLine(at(a + k * up), at(b + k * up), 1.0f, dim);
  }

  // An arrow the forward way, the same size on screen at every zoom.
  const PhColor green{0.0f, 1.0f, 0.47f, 1.0f};
  const float px = context.worldPerPixel;
  const PhVector2f mid = a + 0.5f * d;
  const PhVector2f tip = mid + 30.0f * px * up;
  const PhVector2f along = d / length;
  context.batch.addLine(at(mid), at(tip), 2.0f, green);
  for (const float k : {1.0f, -1.0f})
    context.batch.addLine(at(tip), at(tip - 8.0f * px * up + k * 6.0f * px * along),
                          2.0f, green);
}

PH_REGISTRATION {
  PhType<PhCountingLineComponent2d>("CountingLineComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::NodePreset, "Counting Line")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::Description,
                 "Counts the tracks of the Detection Tracker on this node or "
                 "above it that cross its node's x axis, each way, by class")
      .property("length", &PhCountingLineComponent2d::getLength,
                &PhCountingLineComponent2d::setLength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How long the line is, about the node's origin along its x "
            "(world units, before the node's scale)")
      .property("anchor", &PhCountingLineComponent2d::getAnchor,
                &PhCountingLineComponent2d::setAnchor)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Where down its box a track is: 0 its top, 0.5 its middle, 1 its "
            "bottom (where a vehicle meets the road)")
      .property("margin", &PhCountingLineComponent2d::getMargin,
                &PhCountingLineComponent2d::setMargin)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "The picture's pixels either side of the line that are neither "
            "side: a track has to be past them to have crossed")
      .property("minHits", &PhCountingLineComponent2d::getMinHits,
                &PhCountingLineComponent2d::setMinHits)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Detections a track needs before its crossing counts")
      .property("minShare", &PhCountingLineComponent2d::getMinShare,
                &PhCountingLineComponent2d::setMinShare)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The share of what a track was found as (by score) one group "
            "has to hold for it to count: a trailer found now as a car, now "
            "as a boat does not")
      .property("classes", &PhCountingLineComponent2d::getClasses,
                &PhCountingLineComponent2d::setClasses)
      .meta(PhMeta::Description,
            "What counts, in groups: comma-separated, the classes of a group "
            "joined by '/' (\"car/truck/bus, motorcycle\"). Empty counts all; "
            "the rest are in the summary all the same")
      .property("forwardName", &PhCountingLineComponent2d::getForwardName,
                &PhCountingLineComponent2d::setForwardName)
      .meta(PhMeta::Description,
            "What Last Event says for a crossing the arrow's way")
      .property("backwardName", &PhCountingLineComponent2d::getBackwardName,
                &PhCountingLineComponent2d::setBackwardName)
      .meta(PhMeta::Description,
            "What Last Event says for a crossing against the arrow")
      .readonly_property("forwardCount",
                         &PhCountingLineComponent2d::getForwardCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("backwardCount",
                         &PhCountingLineComponent2d::getBackwardCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("net", &PhCountingLineComponent2d::getNet)
      .meta(PhMeta::Transient, true)
      .readonly_property("crossings", &PhCountingLineComponent2d::getCrossings)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Counted crossings either way: one more for each, with Last Id, "
            "Last Label and Last Event saying what it was")
      .readonly_property("lastId", &PhCountingLineComponent2d::getLastId)
      .meta(PhMeta::Transient, true)
      .readonly_property("lastLabel", &PhCountingLineComponent2d::getLastLabel)
      .meta(PhMeta::Transient, true)
      .readonly_property("lastEvent", &PhCountingLineComponent2d::getLastEvent)
      .meta(PhMeta::Transient, true)
      .readonly_property("summary", &PhCountingLineComponent2d::getSummary)
      .meta(PhMeta::Transient, true)
      .readonly_property("recentCrossings",
                         &PhCountingLineComponent2d::getRecentCrossings)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The last counted crossings, a line each: number, event, class, "
            "track id, split by tabs")
      .method("resetCounts", &PhCountingLineComponent2d::resetCounts)
      .meta(PhMeta::Description, "Start the counts over");
}
