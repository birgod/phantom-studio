#include "scene/graph/nodes/cv/PhCountCrossingsNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhClassNames.hpp"
#include "cv/PhLineCounting.hpp"
#include "cv/PhObjectDetection.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

namespace {

// Track Detections' columns; the last, what it was found as in this picture,
// may be missing.
constexpr int kId = 0, kX = 1, kY = 2, kWidth = 3, kHeight = 4, kScore = 5,
              kLabel = 6, kSeen = 10, kHits = 11, kFoundAs = 12;
constexpr int64_t kColumns = 12;

std::vector<PhTrackedDetection> tracksOf(const PhTensor *rows) {
  std::vector<PhTrackedDetection> tracks;
  if (!rows || !rows->floatData() || rows->rank() != 2 ||
      rows->dim(1) < kColumns)
    return tracks;
  const int64_t width = rows->dim(1);
  for (int64_t i = 0; i < rows->dim(0); ++i) {
    const float *r = rows->floatData() + i * width;
    PhTrackedDetection t;
    t.id = static_cast<int>(std::lround(r[kId]));
    t.x = r[kX];
    t.y = r[kY];
    t.width = r[kWidth];
    t.height = r[kHeight];
    t.score = r[kScore];
    t.label = static_cast<int>(std::lround(r[kLabel]));
    t.seen = r[kSeen] >= 0.5f;
    t.hits = static_cast<int>(std::lround(r[kHits]));
    t.foundAs = width > kFoundAs && r[kFoundAs] >= 0.0f
                    ? static_cast<int>(std::lround(r[kFoundAs]))
                    : -1;
    tracks.push_back(t);
  }
  return tracks;
}

} // namespace

struct PhCountCrossingsNode::Impl {
  PhLineCounterOptions options;
  std::string forwardName = "enter";
  std::string backwardName = "exit";

  PhLineCounter counter;
  std::deque<PhLineCrossing> events;
  uint64_t seenStep = 0, seenReset = 0;
};

PhCountCrossingsNode::PhCountCrossingsNode() : _impl(std::make_unique<Impl>()) {
  setName("Count Crossings");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("step");
  addExecInput("reset");
  addInput("tracks", "tensor");
  addInput("names", "string");
  addInput("image", "image");
  addOutput("forwardCount", "number");
  addOutput("backwardCount", "number");
  addOutput("net", "number");
  addOutput("id", "number");
  addOutput("label", "string");
  addOutput("event", "string");
  addOutput("summary", "string");
  addOutput("image", "image");
  addExecOutput("forward");
  addExecOutput("backward");
}

PhCountCrossingsNode::~PhCountCrossingsNode() = default;

#define PH_COUNT_FIELD(Type, Getter, Setter, member, name, limit)              \
  Type PhCountCrossingsNode::Getter() const { return _impl->options.member; }  \
  void PhCountCrossingsNode::Setter(Type value) {                              \
    value = limit;                                                             \
    if (_impl->options.member == value)                                        \
      return;                                                                  \
    _impl->options.member = value;                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_COUNT_FIELD(float, getAnchor, setAnchor, anchor, "anchor",
               std::clamp(value, 0.0f, 1.0f))
PH_COUNT_FIELD(float, getMargin, setMargin, margin, "margin",
               std::max(value, 0.0f))
PH_COUNT_FIELD(int, getMinHits, setMinHits, minHits, "minHits",
               std::max(value, 1))
PH_COUNT_FIELD(float, getMinShare, setMinShare, minShare, "minShare",
               std::clamp(value, 0.0f, 1.0f))
#undef PH_COUNT_FIELD

PhVector2f PhCountCrossingsNode::getLineStart() const {
  return _impl->options.start;
}
void PhCountCrossingsNode::setLineStart(const PhVector2f &point) {
  if (_impl->options.start == point)
    return;
  _impl->options.start = point;
  notifyPropertyChanged("lineStart");
}
PhVector2f PhCountCrossingsNode::getLineEnd() const {
  return _impl->options.end;
}
void PhCountCrossingsNode::setLineEnd(const PhVector2f &point) {
  if (_impl->options.end == point)
    return;
  _impl->options.end = point;
  notifyPropertyChanged("lineEnd");
}

const std::string &PhCountCrossingsNode::getClasses() const {
  return _impl->options.classes;
}
void PhCountCrossingsNode::setClasses(const std::string &classes) {
  if (_impl->options.classes == classes)
    return;
  _impl->options.classes = classes;
  notifyPropertyChanged("classes");
}
const std::string &PhCountCrossingsNode::getForwardName() const {
  return _impl->forwardName;
}
void PhCountCrossingsNode::setForwardName(const std::string &name) {
  if (_impl->forwardName == name)
    return;
  _impl->forwardName = name;
  notifyPropertyChanged("forwardName");
}
const std::string &PhCountCrossingsNode::getBackwardName() const {
  return _impl->backwardName;
}
void PhCountCrossingsNode::setBackwardName(const std::string &name) {
  if (_impl->backwardName == name)
    return;
  _impl->backwardName = name;
  notifyPropertyChanged("backwardName");
}

int PhCountCrossingsNode::forwardCount() const {
  return _impl->counter.forwardCount();
}
int PhCountCrossingsNode::backwardCount() const {
  return _impl->counter.backwardCount();
}
std::map<int, std::pair<int, int>> PhCountCrossingsNode::tally() const {
  return _impl->counter.tally();
}

void PhCountCrossingsNode::onStart() {
  _impl->counter.reset();
  _impl->events.clear();
  _impl->seenStep = findInput("step")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

void PhCountCrossingsNode::process() {
  Impl &impl = *_impl;
  // Detect Objects' names, when wired: a model with classes of its own.
  PhLineCounterOptions options = impl.options;
  if (const PhVariant &names = findInput("names")->value(); names.isString())
    options.names = phParseClassNames(names.toString());
  impl.counter.setOptions(options);
  if (const uint64_t r = findInput("reset")->revision(); r != impl.seenReset) {
    impl.seenReset = r;
    impl.counter.resetCounts();
    impl.events.clear();
  }
  if (const uint64_t s = findInput("step")->revision(); s != impl.seenStep) {
    impl.seenStep = s;
    const auto rows = findInput("tracks")->value().getAs<PhTensor>();
    const auto tracks = tracksOf(rows.get());
    for (const PhLineCrossing &c : impl.counter.update(tracks))
      if (c.counts)
        impl.events.push_back(c);
  }

  const int forward = impl.counter.forwardCount();
  const int backward = impl.counter.backwardCount();
  findOutput("forwardCount")->setValue(static_cast<double>(forward));
  findOutput("backwardCount")->setValue(static_cast<double>(backward));
  findOutput("net")->setValue(static_cast<double>(forward - backward));
  std::string summary;
  for (const auto &[label, counts] : impl.counter.tally()) {
    if (!summary.empty())
      summary += ", ";
    summary += phClassName(options.names, label) + " " + impl.forwardName + " " +
               std::to_string(counts.first) + " " + impl.backwardName + " " +
               std::to_string(counts.second);
  }
  findOutput("summary")->setValue(summary);

  if (const auto picture = findInput("image")->value().getAs<PhImage>()) {
    if (auto shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8)) {
      const PhImagePainter paint{shown->data(), shown->width(),
                                 shown->height()};
      const PhVector2f start = impl.options.start, end = impl.options.end;
      const float margin = impl.options.margin;
      const PhVector2f d = end - start;
      const float length = std::hypot(d.x(), d.y());
      paint.line(start.x(), start.y(), end.x(), end.y(), 2, {255, 230, 0});
      if (length > 0.0f) {
        // The margin either side, and an arrow the forward way.
        const PhVector2f n(-d.y() / length, d.x() / length);
        for (const float k : {margin, -margin}) {
          const PhVector2f a = start + k * n, b = end + k * n;
          paint.line(a.x(), a.y(), b.x(), b.y(), 1, {160, 140, 0});
        }
        const PhVector2f mid = start + 0.5f * d;
        const PhVector2f tip = mid + 30.0f * n;
        paint.line(mid.x(), mid.y(), tip.x(), tip.y(), 2, {0, 255, 120});
        const PhVector2f along = d / length;
        for (const float k : {1.0f, -1.0f}) {
          const PhVector2f barb = tip - 8.0f * n + k * 6.0f * along;
          paint.line(tip.x(), tip.y(), barb.x(), barb.y(), 2, {0, 255, 120});
        }
      }
      findOutput("image")->setValue(PhVariant(shown));
    }
  }

  if (!impl.events.empty()) {
    const PhLineCrossing e = impl.events.front();
    impl.events.pop_front();
    findOutput("id")->setValue(static_cast<double>(e.id));
    findOutput("label")->setValue(phClassName(options.names, e.label));
    findOutput("event")->setValue(e.forward ? impl.forwardName
                                            : impl.backwardName);
    trigger(e.forward ? "forward" : "backward");
  }
}

PH_REGISTRATION {
  PhType<PhCountCrossingsNode>("CountCrossingsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Count Crossings"))
      .property("lineStart", &PhCountCrossingsNode::getLineStart,
                &PhCountCrossingsNode::setLineStart)
      .meta(PhMeta::Description,
            "One end of the line (pixels of the picture the tracks are in).")
      .property("lineEnd", &PhCountCrossingsNode::getLineEnd,
                &PhCountCrossingsNode::setLineEnd)
      .meta(PhMeta::Description,
            "The other end. Crossing from the line's left to its right, "
            "looking from start to end, is forward: the drawn arrow's way.")
      .property("anchor", &PhCountCrossingsNode::getAnchor,
                &PhCountCrossingsNode::setAnchor)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Where down its box a track is: 0 its top, 0.5 its middle, 1 its "
            "bottom (where a vehicle meets the road).")
      .property("margin", &PhCountCrossingsNode::getMargin,
                &PhCountCrossingsNode::setMargin)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Pixels either side of the line that are neither side: a track "
            "has to be past them to have crossed.")
      .property("minHits", &PhCountCrossingsNode::getMinHits,
                &PhCountCrossingsNode::setMinHits)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Detections a track needs before its crossing counts.")
      .property("minShare", &PhCountCrossingsNode::getMinShare,
                &PhCountCrossingsNode::setMinShare)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The share of what a track was found as (by score) that one "
            "group has to hold for it to count: a trailer found now as a "
            "car, now as a boat or a motorcycle does not.")
      .property("classes", &PhCountCrossingsNode::getClasses,
                &PhCountCrossingsNode::setClasses)
      .meta(PhMeta::Description,
            "What counts, in groups: comma-separated, the classes of a group "
            "joined by '/' (\"car/truck/bus, motorcycle\"). A track counts "
            "when one group is most of what it was found as, as the class of "
            "that group it was found as most. Empty counts all. The rest are "
            "tallied in the summary all the same.")
      .property("forwardName", &PhCountCrossingsNode::getForwardName,
                &PhCountCrossingsNode::setForwardName)
      .meta(PhMeta::Description, "What `event` says for a forward crossing.")
      .property("backwardName", &PhCountCrossingsNode::getBackwardName,
                &PhCountCrossingsNode::setBackwardName)
      .meta(PhMeta::Description, "What `event` says for a backward crossing.");
}
