#include "scene/graph/nodes/cv/PhTrackObjectsNode.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhObjectTracking.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <deque>
#include <iterator>
#include <set>

namespace {

constexpr int64_t kColumns = 9;
// A gap longer than this is not how fast things move.
constexpr float kLongestStep = 0.5f;

} // namespace

struct PhTrackObjectsNode::Impl {
  PhObjectTrackerOptions options;
  PhObjectTracker tracker;
  int64_t lastNs = 0;
  uint64_t sequence = 0;
  std::set<int> known;
  std::deque<std::pair<int, bool>> news;

  Impl() {
    // Pixels: a person a few metres off is a hundred or so across.
    options.trackDistance = 80.0f;
    options.stopSpeed = 20.0f;
    options.measurementNoise = 3.0f;
    options.manoeuvre = 2000.0f;
    options.fastestSpeed = 1500.0f;
  }
};

PhTrackObjectsNode::PhTrackObjectsNode() : _impl(std::make_unique<Impl>()) {
  setName("Track Objects");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("boxes", "tensor");
  addOutput("objects", "tensor");
  addOutput("frame", "objectFrame");
  addOutput("count", "number");
  addOutput("id", "number");
  addExecOutput("appeared");
  addExecOutput("disappeared");
}

PhTrackObjectsNode::~PhTrackObjectsNode() = default;

#define PH_TRACK_FIELD(Getter, Setter, member, name, limit)                    \
  float PhTrackObjectsNode::Getter() const { return _impl->options.member; }   \
  void PhTrackObjectsNode::Setter(float value) {                               \
    value = limit;                                                             \
    if (_impl->options.member == value)                                        \
      return;                                                                  \
    _impl->options.member = value;                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_TRACK_FIELD(getTrackDistance, setTrackDistance, trackDistance,
               "trackDistance", std::max(value, 0.001f))
PH_TRACK_FIELD(getAppearTime, setAppearTime, appearTime, "appearTime",
               std::max(value, 0.0f))
PH_TRACK_FIELD(getLostTime, setLostTime, lostTime, "lostTime",
               std::max(value, 0.0f))
PH_TRACK_FIELD(getStopSpeed, setStopSpeed, stopSpeed, "stopSpeed",
               std::max(value, 0.0f))
#undef PH_TRACK_FIELD

void PhTrackObjectsNode::onStart() {
  _impl->tracker.reset();
  _impl->lastNs = 0;
  _impl->known.clear();
  _impl->news.clear();
}

void PhTrackObjectsNode::process() {
  // A box's centre and corners, on the tracker's plane: x across, y as its z.
  std::vector<PhPointGroup> groups;
  if (const auto rows = findInput("boxes")->value().getAs<PhTensor>();
      rows && rows->floatData() && rows->rank() == 2 && rows->dim(1) >= 4) {
    const int64_t width = rows->dim(1);
    for (int64_t i = 0; i < rows->dim(0); ++i) {
      const float *r = rows->floatData() + i * width;
      PhPointGroup group;
      group.min = PhVector2f(r[0], r[1]);
      group.max = PhVector2f(r[0] + r[2], r[1] + r[3]);
      group.centre = 0.5f * (group.min + group.max);
      group.points = 1;
      groups.push_back(group);
    }
  }

  const int64_t now = PhFrameStamp::now();
  const float dt =
      _impl->lastNs ? std::min(static_cast<float>(now - _impl->lastNs) / 1e9f,
                               kLongestStep)
                    : 0.0f;
  _impl->lastNs = now;
  _impl->tracker.options = _impl->options;
  const std::vector<PhTrackedObject> &tracked =
      _impl->tracker.update(groups, dt);

  std::vector<float> values;
  values.reserve(tracked.size() * kColumns);
  std::set<int> present;
  for (const PhTrackedObject &object : tracked) {
    present.insert(object.id);
    if (!_impl->known.contains(object.id))
      _impl->news.emplace_back(object.id, true);
    values.insert(values.end(),
                  {static_cast<float>(object.id), object.position.x(),
                   object.position.z(), object.velocity.x(),
                   object.velocity.z(), object.width, object.depth,
                   static_cast<float>(object.motion),
                   object.seen ? 1.0f : 0.0f});
  }
  std::vector<int> gone;
  std::ranges::set_difference(_impl->known, present, std::back_inserter(gone));
  for (const int id : gone)
    _impl->news.emplace_back(id, false);
  _impl->known = std::move(present);

  auto frame = std::make_shared<PhObjectFrame>();
  frame->stamp.sequence = ++_impl->sequence;
  frame->stamp.hostTimeNs = now;
  frame->objects = tracked;

  const auto count = static_cast<int64_t>(tracked.size());
  findOutput("objects")->setValue(
      count ? PhVariant(PhTensor::fromFloats({count, kColumns}, values.data()))
            : PhVariant());
  findOutput("frame")->setValue(PhVariant(frame));
  findOutput("count")->setValue(static_cast<double>(count));
  if (!_impl->news.empty()) {
    const auto [id, came] = _impl->news.front();
    _impl->news.pop_front();
    findOutput("id")->setValue(static_cast<double>(id));
    trigger(came ? "appeared" : "disappeared");
  }
}

PH_REGISTRATION {
  PhType<PhTrackObjectsNode>("TrackObjectsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Track Objects"))
      .property("trackDistance", &PhTrackObjectsNode::getTrackDistance,
                &PhTrackObjectsNode::setTrackDistance)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Description,
            "How far (pixels, in the boxes' units) from where one was going a "
            "box can still be it.")
      .property("appearTime", &PhTrackObjectsNode::getAppearTime,
                &PhTrackObjectsNode::setAppearTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds a new box has to go on being found before it counts.")
      .property("lostTime", &PhTrackObjectsNode::getLostTime,
                &PhTrackObjectsNode::setLostTime)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds one goes on being followed with nothing found of it.")
      .property("stopSpeed", &PhTrackObjectsNode::getStopSpeed,
                &PhTrackObjectsNode::setStopSpeed)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Below this speed (a second, in the boxes' units) it is not "
            "moving.");
}
