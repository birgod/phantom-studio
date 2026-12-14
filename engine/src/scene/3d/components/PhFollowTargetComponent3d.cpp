#include "scene/3d/components/PhFollowTargetComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "cv/PhLiveDepth.hpp"
#include "cv/PhObjectTracking.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/sensor/PhSensors.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhClearanceComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
// Every fourth pixel each way, as the Clearance component takes them.
constexpr int kDepthStride = 4;
// Points a cell needs, and a group: fewer is noise.
constexpr int kCellPoints = 2;
constexpr int kGroupPoints = 8;
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
// The trail: a point each this far, at most this many; the target's own
// cells (this near where it is now) stay in the way.
constexpr float kTrailStep = 0.1f;
constexpr size_t kTrailPoints = 4000;
constexpr float kTrailSkip = 0.4f;
// How a thing has looked: frames looking like legs against frames surely not
// a person, each frame's count kept this much the next. A person is one that
// has looked like legs (kPersonLegs) twice as often as not; a frame cut off by
// the view's side counts for neither. A box looks like legs at the one
// distance where its top meets the view's, and close by, where it goes on up
// out of the view; a person half out of view, or turning, does not look like
// one every frame.
constexpr float kLookMemory = 0.9f;
// A person's legs are this far apart at most, walking.
constexpr float kStride = 0.5f;
constexpr float kPersonLegs = 2.0f;
} // namespace

struct PhFollowTargetComponent3d::Impl {
  bool active = false;
  PhRef<PhSensorSourceResource> depthSource;
  std::string depthSensor;
  float range = 4.0f;
  float low = 0.1f;
  float high = 1.2f;
  float cellSize = 0.05f;
  float groupDistance = 0.12f;
  float largest = 1.0f;
  float acquireRange = 2.5f;
  float acquireAngle = 40.0f;
  float reacquireDistance = 0.6f;
  float predictTime = 2.0f;
  float keepDistance = 1.0f;
  float trailRadius = 0.3f;
  bool peopleOnly = false;
  float legWidth = 0.25f;

  PhObjectTracker tracker;
  // How each thing has looked (kLookMemory).
  struct Looks {
    float legs = 0.0f;
    float nots = 0.0f;
  };
  std::unordered_map<int, Looks> looks;
  int peopleSeen = 0;
  float viewAngle = 0.0f;
  int64_t lastDepthNs = -1;
  int objects = 0;
  int targetId = 0;
  bool tracking = false;
  bool everTracked = false;
  PhVector3f target = PhVector3f::Zero();
  // Where it was last seen and going; for how long it has not been seen.
  PhVector2f lastSeen = PhVector2f(0.0f, 0.0f);
  PhVector2f velocity = PhVector2f(0.0f, 0.0f);
  float lostFor = 0.0f;
  // Where it has been seen, a point every kTrailStep; told to the Clearance
  // component (passedBy) while that is set.
  std::vector<PhVector2f> trail;
  bool passedSet = false;
  float targetSpeed = 0.0f;
  float distance = 0.0f;
  float bearing = 0.0f;
  PhStatus status;

  bool isPerson(int id) const {
    const auto it = looks.find(id);
    return it != looks.end() && it->second.legs >= kPersonLegs &&
           it->second.legs >= 2.0f * it->second.nots;
  }

  void reset() {
    tracker.reset();
    looks.clear();
    peopleSeen = 0;
    lastDepthNs = -1;
    objects = 0;
    targetId = 0;
    tracking = everTracked = false;
    velocity = PhVector2f(0.0f, 0.0f);
    trail.clear();
    targetSpeed = distance = bearing = lostFor = 0.0f;
  }
};

PhFollowTargetComponent3d::PhFollowTargetComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->tracker.options.trackDistance = 0.5f;
  _impl->tracker.options.lostTime = 1.0f;
}

PhFollowTargetComponent3d::~PhFollowTargetComponent3d() = default;

bool PhFollowTargetComponent3d::isActive() const { return _impl->active; }

void PhFollowTargetComponent3d::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  _impl->reset();
  notifyPropertyChanged("active");
}

PhRef<PhSensorSourceResource>
PhFollowTargetComponent3d::getDepthSource() const {
  return _impl->depthSource.shared();
}

void PhFollowTargetComponent3d::setDepthSource(
    PhRef<PhSensorSourceResource> source) {
  if (_impl->depthSource.shared() == source.shared())
    return;
  _impl->depthSource = source.shared();
  notifyPropertyChanged("depthSource");
}

const std::string &PhFollowTargetComponent3d::getDepthSensor() const {
  return _impl->depthSensor;
}

void PhFollowTargetComponent3d::setDepthSensor(const std::string &name) {
  if (_impl->depthSensor == name)
    return;
  _impl->depthSensor = name;
  notifyPropertyChanged("depthSensor");
}

std::string PhFollowTargetComponent3d::getDepthSensorListStr() const {
  auto *source = _impl->depthSource.get();
  return source ? source->getSensorListStr(PhDepthFrame::kKind) : std::string();
}

#define PH_FOLLOW_VALUE(Get, Set, field, name, clamp)                          \
  float PhFollowTargetComponent3d::Get() const { return _impl->field; }        \
  void PhFollowTargetComponent3d::Set(float value) {                           \
    value = clamp;                                                             \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    notifyPropertyChanged(name);                                               \
  }

PH_FOLLOW_VALUE(getRange, setRange, range, "range", std::max(0.0f, value))
PH_FOLLOW_VALUE(getLow, setLow, low, "low", value)
PH_FOLLOW_VALUE(getHigh, setHigh, high, "high", value)
PH_FOLLOW_VALUE(getCellSize, setCellSize, cellSize, "cellSize",
                std::max(0.005f, value))
PH_FOLLOW_VALUE(getGroupDistance, setGroupDistance, groupDistance,
                "groupDistance", std::max(0.0f, value))
PH_FOLLOW_VALUE(getLargest, setLargest, largest, "largest",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getTrackDistance, setTrackDistance,
                tracker.options.trackDistance, "trackDistance",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getLostTime, setLostTime, tracker.options.lostTime, "lostTime",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getStopSpeed, setStopSpeed, tracker.options.stopSpeed,
                "stopSpeed", std::max(0.0f, value))
PH_FOLLOW_VALUE(getAcquireRange, setAcquireRange, acquireRange, "acquireRange",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getAcquireAngle, setAcquireAngle, acquireAngle, "acquireAngle",
                std::clamp(value, 0.0f, 180.0f))
PH_FOLLOW_VALUE(getReacquireDistance, setReacquireDistance, reacquireDistance,
                "reacquireDistance", std::max(0.0f, value))
PH_FOLLOW_VALUE(getPredictTime, setPredictTime, predictTime, "predictTime",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getKeepDistance, setKeepDistance, keepDistance, "keepDistance",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getTrailRadius, setTrailRadius, trailRadius, "trailRadius",
                std::max(0.0f, value))
PH_FOLLOW_VALUE(getLegWidth, setLegWidth, legWidth, "legWidth",
                std::max(0.0f, value))

#undef PH_FOLLOW_VALUE

bool PhFollowTargetComponent3d::isPeopleOnly() const {
  return _impl->peopleOnly;
}

void PhFollowTargetComponent3d::setPeopleOnly(bool only) {
  if (_impl->peopleOnly == only)
    return;
  _impl->peopleOnly = only;
  notifyPropertyChanged("peopleOnly");
}

bool PhFollowTargetComponent3d::isTracking() const { return _impl->tracking; }
bool PhFollowTargetComponent3d::isTargetPerson() const {
  return _impl->targetId != 0 && _impl->isPerson(_impl->targetId);
}
int PhFollowTargetComponent3d::getPeopleSeen() const {
  return _impl->peopleSeen;
}
float PhFollowTargetComponent3d::getViewAngle() const {
  return _impl->viewAngle;
}
int PhFollowTargetComponent3d::getTargetId() const { return _impl->targetId; }
PhVector3f PhFollowTargetComponent3d::getTarget() const {
  return _impl->target;
}
float PhFollowTargetComponent3d::getTargetSpeed() const {
  return _impl->targetSpeed;
}
float PhFollowTargetComponent3d::getDistance() const { return _impl->distance; }
float PhFollowTargetComponent3d::getBearing() const { return _impl->bearing; }
float PhFollowTargetComponent3d::getLostFor() const { return _impl->lostFor; }
int PhFollowTargetComponent3d::getObjects() const { return _impl->objects; }
PhDiagnostic PhFollowTargetComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhFollowTargetComponent3d::onStart() {
  _impl->reset();
  _impl->status.report(PhDiagnostic::info("Not following."));
}

void PhFollowTargetComponent3d::onUpdate(double) {
  Impl &impl = *_impl;
  const auto say = [&](PhDiagnostic why) {
    impl.status.report(std::move(why));
  };
  PhNode3d *node = getNode();
  auto *clearance =
      node ? node->getComponent<PhClearanceComponent3d>() : nullptr;
  if (!impl.active) {
    impl.tracking = false;
    impl.targetId = 0;
    if (impl.passedSet && clearance)
      clearance->setPassedBy({}, 0.0f);
    impl.passedSet = false;
    return say(PhDiagnostic::info("Not following."));
  }
  if (!clearance) {
    impl.tracking = false;
    return say(PhDiagnostic::warning(
        "Needs a Clearance component on the same node: where the camera "
        "is on the map."));
  }
  const auto grid = clearance->getGrid();
  auto *slam = clearance->getSource().get();
  const auto poseSensor =
      slam ? slam->find<PhPoseSensor>(clearance->getPoseSensor()) : nullptr;
  const auto pose = poseSensor ? poseSensor->latest() : nullptr;
  if (!clearance->isValid() || !grid || !pose) {
    impl.tracking = false;
    return say(PhDiagnostic::info("Waiting for the map and the pose."));
  }
  const PhRef<PhSensorSourceResource> ownDepth = impl.depthSource.shared();
  const PhRef<PhSensorSourceResource> depthRef =
      ownDepth.get() ? ownDepth : clearance->getDepthSource();
  auto *depthSource = depthRef.get();
  const auto depthSensor =
      depthSource ? depthSource->find<PhDepthSensor>(impl.depthSensor)
                  : nullptr;
  const auto depth = depthSensor ? depthSensor->latest() : nullptr;
  if (!depth || !depth->depth) {
    impl.tracking = false;
    return say(PhDiagnostic::info("Waiting for the depth."));
  }

  const PhVector2f base = clearance->getBasePosition();
  const PhVector2f heading = clearance->getBaseHeading();
  const PhVector2f leftward(-heading.y(), heading.x());
  const auto bearingTo = [&](const PhVector2f &at) {
    const PhVector2f d = at - base;
    return std::atan2(d.dot(leftward), d.dot(heading));
  };

  if (depth->stamp.hostTimeNs != impl.lastDepthNs) {
    const float dt = impl.lastDepthNs < 0
                         ? 1.0f / 15.0f
                         : (depth->stamp.hostTimeNs - impl.lastDepthNs) * 1e-9f;
    impl.lastDepthNs = depth->stamp.hostTimeNs;
    const PhCameraIntrinsics &lens = depth->intrinsics;
    if (lens.fx > 0.0f)
      impl.viewAngle = std::atan(
          std::min(lens.cx, static_cast<float>(lens.width) - lens.cx) /
          lens.fx);
    const PhLevelledDepth seen =
        phLevelledDepth(*depth, pose->position, pose->rotation, grid->floorY,
                        kDepthStride, impl.range);
    PhFloorGrid cells(impl.cellSize);
    std::vector<PhVector3f> standing;
    std::vector<PhViewMargins> margins;
    for (size_t i = 0; i < seen.points.size(); ++i) {
      const PhVector3f &p = seen.points[i];
      const float height = p.y() - seen.floorY;
      if (height < impl.low || height > impl.high)
        continue;
      standing.emplace_back(p.x(), height, p.z());
      margins.push_back(phViewMargins(depth->intrinsics, seen.inCamera[i]));
      cells.add(standing.back());
    }
    std::vector<PhPointGroup> groups;
    for (const PhPointGroup &group :
         phGroupCells(cells, impl.groupDistance, kCellPoints)) {
      const PhVector2f size = group.max - group.min;
      if (group.points >= kGroupPoints &&
          std::max(size.x(), size.y()) <= impl.largest)
        groups.push_back(group);
    }
    PhLegsOptions legsOptions;
    legsOptions.legWidth = impl.legWidth;
    legsOptions.high = impl.high;
    std::vector<PhLegsLook> groupLooks =
        phLooksLikeLegs(standing, margins, groups, legsOptions);
    phPairLegs(groups, groupLooks, kStride, legsOptions.personWidth);
    const auto &objects = impl.tracker.update(groups, std::max(dt, 1e-3f));
    impl.objects = static_cast<int>(objects.size());
    const std::vector<int> &ids = impl.tracker.groupIds();
    std::unordered_map<int, PhLegsLook> lookNow;
    for (size_t g = 0; g < groups.size() && g < ids.size(); ++g)
      if (ids[g] != 0)
        lookNow[ids[g]] = groupLooks[g];
    for (const auto &[id, look] : lookNow) {
      Impl::Looks &tally = impl.looks[id];
      if (look == PhLegsLook::Maybe)
        continue; // cut off by the view's side: says nothing
      tally.legs = tally.legs * kLookMemory + (look == PhLegsLook::Legs);
      tally.nots = tally.nots * kLookMemory + (look == PhLegsLook::Not);
    }
    // Forget what the tracker has.
    std::unordered_set<int> known;
    for (const PhTrackedObject &object : objects)
      known.insert(object.id);
    for (const int id : ids)
      known.insert(id);
    std::erase_if(impl.looks, [&](const auto &entry) {
      return !known.contains(entry.first);
    });
    impl.peopleSeen = 0;
    for (const PhTrackedObject &object : objects)
      impl.peopleSeen += object.seen && impl.isPerson(object.id);
    const auto wanted = [&](const PhTrackedObject &object) {
      return !impl.peopleOnly || impl.isPerson(object.id);
    };

    const PhTrackedObject *kept = nullptr;
    for (const PhTrackedObject &object : objects)
      if (object.id == impl.targetId && wanted(object))
        kept = &object;
    const auto at = [](const PhTrackedObject &object) {
      return PhVector2f(object.position.x(), object.position.z());
    };
    if ((!kept || !kept->seen) && impl.everTracked) {
      // Lost by the tracker, or kept by it unseen while another track has
      // taken them up (a leg seen alone a while): the nearest thing to where
      // it would be now, going on as it went, within a circle that grows as
      // it walks. Seen things first.
      const float ahead = std::min(impl.lostFor + dt, impl.predictTime);
      const PhVector2f expected = impl.lastSeen + impl.velocity * ahead;
      const float radius =
          impl.reacquireDistance + impl.velocity.length() * ahead;
      const PhTrackedObject *nearest = nullptr;
      for (const bool seenOnly : {true, false}) {
        float best = radius;
        for (const PhTrackedObject &object : objects)
          if (const float d = (at(object) - expected).length();
              wanted(object) && (object.seen || !seenOnly) && d <= best) {
            best = d;
            nearest = &object;
          }
        if (nearest || kept)
          break; // an unseen target is kept over another unseen thing
      }
      if (nearest)
        kept = nearest;
    }
    if (!kept && !impl.everTracked) {
      // The nearest thing ahead, seen now. Not the nearest that moves: a
      // box's points shift as the robot walks, and read as moving.
      float best = impl.acquireRange;
      for (const PhTrackedObject &object : objects) {
        const float d = (at(object) - base).length();
        if (object.seen && wanted(object) && d <= best &&
            std::abs(bearingTo(at(object))) <= impl.acquireAngle * kRadians) {
          best = d;
          kept = &object;
        }
      }
    }
    impl.tracking = kept != nullptr;
    if (kept) {
      impl.everTracked = true;
      impl.targetId = kept->id;
      impl.target =
          PhVector3f(kept->position.x(), seen.floorY, kept->position.z());
      impl.targetSpeed = std::hypot(kept->velocity.x(), kept->velocity.z());
      const auto now = lookNow.find(kept->id);
      const bool hijacked = impl.peopleOnly && kept->seen &&
                            now != lookNow.end() &&
                            now->second == PhLegsLook::Not;
      if (hijacked) {
        // Taken over for a frame by what is no person (a wall beside them):
        // where it was going, not where that is.
        impl.lostFor += dt;
        const PhVector2f expected =
            impl.lastSeen +
            impl.velocity * std::min(impl.lostFor, impl.predictTime);
        impl.target = PhVector3f(expected.x(), seen.floorY, expected.y());
      } else if (kept->seen) {
        impl.lastSeen = at(*kept);
        if (impl.trail.empty() ||
            (impl.lastSeen - impl.trail.back()).length() >= kTrailStep) {
          if (impl.trail.size() >= kTrailPoints)
            impl.trail.erase(impl.trail.begin());
          impl.trail.push_back(impl.lastSeen);
        }
        impl.velocity = kept->motion == PhObjectMotion::Moving
                            ? PhVector2f(kept->velocity.x(), kept->velocity.z())
                            : PhVector2f(0.0f, 0.0f);
        impl.lostFor = 0.0f;
      } else {
        impl.lostFor += dt;
      }
    } else if (impl.everTracked) {
      impl.lostFor += dt;
      const PhVector2f expected =
          impl.lastSeen +
          impl.velocity * std::min(impl.lostFor, impl.predictTime);
      impl.target = PhVector3f(expected.x(), seen.floorY, expected.y());
    }
  }

  if (!impl.everTracked)
    return say(PhDiagnostic::info(std::format(
        "Looking for {} to follow within {:.1f} m ahead; {} things seen, {} "
        "of them people.",
        impl.peopleOnly ? "someone" : "something", impl.acquireRange,
        impl.objects, impl.peopleSeen)));

  const PhVector2f target(impl.target.x(), impl.target.z());
  if (impl.trailRadius > 0.0f) {
    std::vector<PhVector2f> passed;
    passed.reserve(impl.trail.size());
    for (const PhVector2f &p : impl.trail)
      if (!impl.tracking || (p - target).length() > kTrailSkip)
        passed.push_back(p);
    clearance->setPassedBy(std::move(passed), impl.trailRadius);
    impl.passedSet = true;
  } else if (impl.passedSet) {
    clearance->setPassedBy({}, 0.0f);
    impl.passedSet = false;
  }
  impl.distance = (target - base).length();
  impl.bearing = bearingTo(target);
  if (!impl.tracking)
    return say(PhDiagnostic::warning(std::format(
        "Lost #{} for {:.1f} s; looking {:.2f} m away, {:+.0f} deg, where it "
        "would be now.",
        impl.targetId, impl.lostFor, impl.distance, impl.bearing / kRadians)));
  impl.status.report(PhDiagnostic::ok(std::format(
      "Following #{} ({}): {:.2f} m away, {:+.0f} deg, at {:.2f} m/s; {} "
      "things seen, {} of them people.",
      impl.targetId, isTargetPerson() ? "a person" : "a thing", impl.distance,
      impl.bearing / kRadians, impl.targetSpeed, impl.objects,
      impl.peopleSeen)));
}

PH_REGISTRATION {
  PhType<PhFollowTargetComponent3d>("FollowTargetComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Sensor")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Something for a robot to follow, found by its depth camera "
                 "alone: the nearest thing ahead (or person, by their legs), "
                 "kept by its id, and a goal short of it for a navigator.")
      .method("getDepthSensorListStr",
              &PhFollowTargetComponent3d::getDepthSensorListStr)
      .property("active", &PhFollowTargetComponent3d::isActive,
                &PhFollowTargetComponent3d::setActive)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Looking for a target and keeping it; off, it lets it go. On "
            "again, it takes a new one.")
      .property("depthSource", &PhFollowTargetComponent3d::getDepthSource,
                &PhFollowTargetComponent3d::setDepthSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The depth camera; empty, the Clearance component's.")
      .property("depthSensor", &PhFollowTargetComponent3d::getDepthSensor,
                &PhFollowTargetComponent3d::setDepthSensor)
      .meta("options_method", "getDepthSensorListStr")
      .meta(PhMeta::Description, "Which depth, by name; empty is the first.")
      .property("range", &PhFollowTargetComponent3d::getRange,
                &PhFollowTargetComponent3d::setRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "How far along the view the depth is taken.")
      .property("low", &PhFollowTargetComponent3d::getLow,
                &PhFollowTargetComponent3d::setLow)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "What stands from this high over the floor counts.")
      .property("high", &PhFollowTargetComponent3d::getHigh,
                &PhFollowTargetComponent3d::setHigh)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Up to this high.")
      .property("cellSize", &PhFollowTargetComponent3d::getCellSize,
                &PhFollowTargetComponent3d::setCellSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.005f)
      .meta(PhMeta::Description, "Seen from above, in cells this size.")
      .property("groupDistance", &PhFollowTargetComponent3d::getGroupDistance,
                &PhFollowTargetComponent3d::setGroupDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Cells this near each other are one thing: a person's two legs.")
      .property("largest", &PhFollowTargetComponent3d::getLargest,
                &PhFollowTargetComponent3d::setLargest)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Larger across is a wall or furniture, left out.")
      .property("trackDistance", &PhFollowTargetComponent3d::getTrackDistance,
                &PhFollowTargetComponent3d::setTrackDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "A thing this near to where one was expected is the same.")
      .property("lostTime", &PhFollowTargetComponent3d::getLostTime,
                &PhFollowTargetComponent3d::setLostTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "A thing not seen is kept where it was going this long.")
      .property("stopSpeed", &PhFollowTargetComponent3d::getStopSpeed,
                &PhFollowTargetComponent3d::setStopSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "Slower is not moving.")
      .property("acquireRange", &PhFollowTargetComponent3d::getAcquireRange,
                &PhFollowTargetComponent3d::setAcquireRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "A target is taken this near.")
      .property("acquireAngle", &PhFollowTargetComponent3d::getAcquireAngle,
                &PhFollowTargetComponent3d::setAcquireAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 180.0f)
      .meta(PhMeta::Description,
            "And this far either side of the robot's heading.")
      .property("reacquireDistance",
                &PhFollowTargetComponent3d::getReacquireDistance,
                &PhFollowTargetComponent3d::setReacquireDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Lost, the nearest thing this near to where it would be now is "
            "taken; the circle grows with how far it would have walked.")
      .property("predictTime", &PhFollowTargetComponent3d::getPredictTime,
                &PhFollowTargetComponent3d::setPredictTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Lost, it is taken to go on as it went for this long, then to "
            "stop there.")
      .property("keepDistance", &PhFollowTargetComponent3d::getKeepDistance,
                &PhFollowTargetComponent3d::setKeepDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How far behind it to stay: a navigator's Stop Short, going to "
            "the target.")
      .property("trailRadius", &PhFollowTargetComponent3d::getTrailRadius,
                &PhFollowTargetComponent3d::setTrailRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "The map keeps the target in the way wherever a keyframe saw it: "
            "the Clearance component takes the cells this near its trail as "
            "free (not where it is now); 0 leaves them.")
      .property("peopleOnly", &PhFollowTargetComponent3d::isPeopleOnly,
                &PhFollowTargetComponent3d::setPeopleOnly)
      .meta(PhMeta::Description,
            "Takes only what looks like a person's legs: narrow, and going "
            "on up out of the view (a camera low over the floor). A pole or a "
            "chair's leg looks the same. Off, anything can be taken.")
      .property("legWidth", &PhFollowTargetComponent3d::getLegWidth,
                &PhFollowTargetComponent3d::setLegWidth)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "A leg is at most this wide.")
      .readonly_property("tracking", &PhFollowTargetComponent3d::isTracking)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "A target is kept now.")
      .readonly_property("targetId", &PhFollowTargetComponent3d::getTargetId)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The target's id; 0 before one is taken.")
      .readonly_property("target", &PhFollowTargetComponent3d::getTarget)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Where it is on the map's floor; lost, where it would be now.")
      .readonly_property("targetSpeed",
                         &PhFollowTargetComponent3d::getTargetSpeed)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How fast it goes.")
      .readonly_property("distance", &PhFollowTargetComponent3d::getDistance)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "From the base to it.")
      .readonly_property("bearing", &PhFollowTargetComponent3d::getBearing)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "rad")
      .meta(PhMeta::Description, "How far to the left of the robot's heading.")
      .readonly_property("lostFor", &PhFollowTargetComponent3d::getLostFor)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "For how long the target has not been seen; 0 seen now.")
      .readonly_property("targetIsPerson",
                         &PhFollowTargetComponent3d::isTargetPerson)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The target has looked like a person.")
      .readonly_property("peopleSeen",
                         &PhFollowTargetComponent3d::getPeopleSeen)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Things seen in the last frame that have looked like people.")
      .readonly_property("viewAngle", &PhFollowTargetComponent3d::getViewAngle)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "rad")
      .meta(PhMeta::Description,
            "Half the depth camera's view across, at its narrower side.")
      .readonly_property("objects", &PhFollowTargetComponent3d::getObjects)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Things found in the last frame.")
      .readonly_property("status", &PhFollowTargetComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "What it follows, or why nothing.");
}
