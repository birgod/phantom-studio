#include "scene/graph/nodes/cv/PhCountCrossingsNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "core/PhString.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhObjectDetection.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>
#include <unordered_map>
#include <vector>

namespace {

// Track Detections' columns; the last, what it was found as in this picture,
// may be missing.
constexpr int kId = 0, kX = 1, kY = 2, kWidth = 3, kHeight = 4, kScore = 5,
              kLabel = 6, kSeen = 10, kHits = 11, kFoundAs = 12;
constexpr int64_t kColumns = 12;

// "car/truck/bus, motorcycle" -> {{car, truck, bus}, {motorcycle}}.
std::vector<std::set<std::string>> classGroups(const std::string &classes) {
  std::vector<std::set<std::string>> groups;
  for (const auto part : PhString::split(classes, ',')) {
    std::set<std::string> group;
    for (const auto member : PhString::split(part, '/'))
      if (const auto name = PhString::trim(member); !name.empty())
        group.insert(PhString::toLower(name));
    if (!group.empty())
      groups.push_back(std::move(group));
  }
  return groups;
}

struct Side {
  int side = 0; // -1 left of the line, 1 right, 0 not yet either
  PhVector2f at = PhVector2f(0.0f, 0.0f); // where it last was on that side
  std::map<int, float> foundAs;           // class -> scores summed
};

struct Event {
  int id = 0;
  int label = 0;
  bool forward = true;
};

} // namespace

struct PhCountCrossingsNode::Impl {
  PhVector2f start = PhVector2f(0.0f, 240.0f);
  PhVector2f end = PhVector2f(640.0f, 240.0f);
  float anchor = 1.0f;
  float margin = 10.0f;
  int minHits = 3;
  float minShare = 0.5f;
  std::string classes = "car/truck/bus, motorcycle";
  std::string forwardName = "enter";
  std::string backwardName = "exit";

  std::unordered_map<int, Side> sides;
  std::map<int, std::pair<int, int>> tally;
  int forward = 0, backward = 0;
  std::deque<Event> events;
  uint64_t seenStep = 0, seenReset = 0;

  // How far right of the line (pixels), and how far along it (0 at its
  // start, 1 at its end).
  std::pair<float, float> place(const PhVector2f &p) const {
    const PhVector2f d = end - start;
    const float length = std::hypot(d.x(), d.y());
    if (length <= 0.0f)
      return {0.0f, -1.0f};
    const PhVector2f v = p - start;
    // y grows downwards: right of the way along is d turned clockwise.
    const float right = (d.x() * v.y() - d.y() * v.x()) / length;
    const float along = (d.x() * v.x() + d.y() * v.y()) / (length * length);
    return {right, along};
  }

  // What it was found as decides whether it counts, and as what.
  void crossed(int id, const Side &s, bool isForward,
               const std::vector<std::set<std::string>> &groups) {
    float total = 0.0f;
    std::vector<float> groupWeight(groups.size(), 0.0f);
    // Of each group, and of no group: the class found as most.
    std::vector<std::pair<int, float>> groupMost(groups.size(), {-1, 0.0f});
    std::pair<int, float> otherMost{-1, 0.0f}, anyMost{-1, 0.0f};
    for (const auto &[label, weight] : s.foundAs) {
      total += weight;
      if (weight > anyMost.second)
        anyMost = {label, weight};
      const std::string name(phCocoLabel(label));
      bool inGroup = false;
      for (size_t g = 0; g < groups.size(); ++g)
        if (groups[g].contains(name)) {
          inGroup = true;
          groupWeight[g] += weight;
          if (weight > groupMost[g].second)
            groupMost[g] = {label, weight};
        }
      if (!inGroup && weight > otherMost.second)
        otherMost = {label, weight};
    }
    if (total <= 0.0f)
      return;
    bool counts = groups.empty();
    int label = anyMost.first;
    if (!groups.empty()) {
      const auto best = std::ranges::max_element(groupWeight);
      const size_t g = static_cast<size_t>(best - groupWeight.begin());
      counts = *best > 0.0f && *best >= minShare * total;
      // One that does not count is in the summary as what it was found as
      // most of what is in no group, when there is any.
      label =
          counts || otherMost.first < 0 ? groupMost[g].first : otherMost.first;
    }
    auto &[f, b] = tally[label];
    ++(isForward ? f : b);
    if (!counts)
      return;
    ++(isForward ? forward : backward);
    events.push_back({id, label, isForward});
  }

  void step(const PhTensor *rows) {
    const auto counted = classGroups(classes);
    std::set<int> present;
    if (rows && rows->floatData() && rows->rank() == 2 &&
        rows->dim(1) >= kColumns) {
      const int64_t width = rows->dim(1);
      for (int64_t i = 0; i < rows->dim(0); ++i) {
        const float *r = rows->floatData() + i * width;
        const int id = static_cast<int>(std::lround(r[kId]));
        present.insert(id);
        // Where it was found, not where it is expected to be.
        if (r[kSeen] < 0.5f)
          continue;
        Side &s = sides[id];
        const int foundAs = width > kFoundAs && r[kFoundAs] >= 0.0f
                                ? static_cast<int>(std::lround(r[kFoundAs]))
                                : static_cast<int>(std::lround(r[kLabel]));
        s.foundAs[foundAs] += std::max(r[kScore], 1e-3f);

        const PhVector2f p(r[kX] + 0.5f * r[kWidth],
                           r[kY] + anchor * r[kHeight]);
        const auto [right, along] = place(p);
        const int now = right > margin ? 1 : right < -margin ? -1 : 0;
        if (now == 0)
          continue;
        if (s.side != 0 && now != s.side) {
          // Between the line's ends: where the way from one side to the
          // other meets it.
          const auto [before, beforeAlong] = place(s.at);
          const float f = before / (before - right);
          const float meets = beforeAlong + f * (along - beforeAlong);
          const int hits = static_cast<int>(std::lround(r[kHits]));
          if (meets >= 0.0f && meets <= 1.0f && hits >= minHits)
            crossed(id, s, now > 0, counted);
        }
        s.side = now;
        s.at = p;
      }
    }
    std::erase_if(sides, [&](const auto &entry) {
      return !present.contains(entry.first);
    });
  }
};

PhCountCrossingsNode::PhCountCrossingsNode() : _impl(std::make_unique<Impl>()) {
  setName("Count Crossings");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("step");
  addExecInput("reset");
  addInput("tracks", "tensor");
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

PhVector2f PhCountCrossingsNode::getLineStart() const { return _impl->start; }
void PhCountCrossingsNode::setLineStart(const PhVector2f &point) {
  if (_impl->start == point)
    return;
  _impl->start = point;
  notifyPropertyChanged("lineStart");
}
PhVector2f PhCountCrossingsNode::getLineEnd() const { return _impl->end; }
void PhCountCrossingsNode::setLineEnd(const PhVector2f &point) {
  if (_impl->end == point)
    return;
  _impl->end = point;
  notifyPropertyChanged("lineEnd");
}
float PhCountCrossingsNode::getAnchor() const { return _impl->anchor; }
void PhCountCrossingsNode::setAnchor(float anchor) {
  anchor = std::clamp(anchor, 0.0f, 1.0f);
  if (_impl->anchor == anchor)
    return;
  _impl->anchor = anchor;
  notifyPropertyChanged("anchor");
}
float PhCountCrossingsNode::getMargin() const { return _impl->margin; }
void PhCountCrossingsNode::setMargin(float pixels) {
  pixels = std::max(pixels, 0.0f);
  if (_impl->margin == pixels)
    return;
  _impl->margin = pixels;
  notifyPropertyChanged("margin");
}
int PhCountCrossingsNode::getMinHits() const { return _impl->minHits; }
void PhCountCrossingsNode::setMinHits(int hits) {
  hits = std::max(hits, 1);
  if (_impl->minHits == hits)
    return;
  _impl->minHits = hits;
  notifyPropertyChanged("minHits");
}
float PhCountCrossingsNode::getMinShare() const { return _impl->minShare; }
void PhCountCrossingsNode::setMinShare(float share) {
  share = std::clamp(share, 0.0f, 1.0f);
  if (_impl->minShare == share)
    return;
  _impl->minShare = share;
  notifyPropertyChanged("minShare");
}
const std::string &PhCountCrossingsNode::getClasses() const {
  return _impl->classes;
}
void PhCountCrossingsNode::setClasses(const std::string &classes) {
  if (_impl->classes == classes)
    return;
  _impl->classes = classes;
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

int PhCountCrossingsNode::forwardCount() const { return _impl->forward; }
int PhCountCrossingsNode::backwardCount() const { return _impl->backward; }
std::map<int, std::pair<int, int>> PhCountCrossingsNode::tally() const {
  return _impl->tally;
}

void PhCountCrossingsNode::onStart() {
  _impl->sides.clear();
  _impl->tally.clear();
  _impl->forward = 0;
  _impl->backward = 0;
  _impl->events.clear();
  _impl->seenStep = findInput("step")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

void PhCountCrossingsNode::process() {
  Impl &impl = *_impl;
  if (const uint64_t r = findInput("reset")->revision(); r != impl.seenReset) {
    impl.seenReset = r;
    impl.tally.clear();
    impl.forward = 0;
    impl.backward = 0;
    impl.events.clear();
  }
  if (const uint64_t s = findInput("step")->revision(); s != impl.seenStep) {
    impl.seenStep = s;
    const auto rows = findInput("tracks")->value().getAs<PhTensor>();
    impl.step(rows.get());
  }

  findOutput("forwardCount")->setValue(static_cast<double>(impl.forward));
  findOutput("backwardCount")->setValue(static_cast<double>(impl.backward));
  findOutput("net")->setValue(
      static_cast<double>(impl.forward - impl.backward));
  std::string summary;
  for (const auto &[label, counts] : impl.tally) {
    if (!summary.empty())
      summary += ", ";
    summary += std::string(phCocoLabel(label)) + " " + impl.forwardName + " " +
               std::to_string(counts.first) + " " + impl.backwardName + " " +
               std::to_string(counts.second);
  }
  findOutput("summary")->setValue(summary);

  if (const auto picture = findInput("image")->value().getAs<PhImage>()) {
    if (auto shown = PhImageOps::convert(*picture, PhPixelFormat::RGBA8)) {
      const PhImagePainter paint{shown->data(), shown->width(),
                                 shown->height()};
      const PhVector2f d = impl.end - impl.start;
      const float length = std::hypot(d.x(), d.y());
      paint.line(impl.start.x(), impl.start.y(), impl.end.x(), impl.end.y(), 2,
                 {255, 230, 0});
      if (length > 0.0f) {
        // The margin either side, and an arrow the forward way.
        const PhVector2f n(-d.y() / length, d.x() / length);
        for (const float k : {impl.margin, -impl.margin}) {
          const PhVector2f a = impl.start + k * n, b = impl.end + k * n;
          paint.line(a.x(), a.y(), b.x(), b.y(), 1, {160, 140, 0});
        }
        const PhVector2f mid = impl.start + 0.5f * d;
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
    const Event e = impl.events.front();
    impl.events.pop_front();
    findOutput("id")->setValue(static_cast<double>(e.id));
    findOutput("label")->setValue(std::string(phCocoLabel(e.label)));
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
