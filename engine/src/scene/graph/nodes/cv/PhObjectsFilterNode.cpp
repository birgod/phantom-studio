#include "scene/graph/nodes/cv/PhObjectsFilterNode.hpp"

#include "cv/PhObjectTracking.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/cv/PhTrackingZoneResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

namespace {

// A gap longer than this is not how long something stood there.
constexpr float kLongestStep = 0.5f;

} // namespace

struct PhObjectsFilterNode::Impl {
  bool useArea = false;
  PhVector2f areaMin = PhVector2f(0.0f, 0.0f);
  PhVector2f areaMax = PhVector2f(1.0f, 1.0f);
  std::vector<std::shared_ptr<PhTrackingZoneResource>> zones;
  float minAge = 0.0f;
  bool onlySeen = false;
  int maxObjects = 0;
  bool normalized = false;

  PhZoneDwell dwell;
  int64_t lastNs = 0;
};

PhObjectsFilterNode::PhObjectsFilterNode() : _impl(std::make_unique<Impl>()) {
  setName("Objects Filter");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frame", "objectFrame");
  addOutput("frame", "objectFrame");
  addOutput("count", "number");
}

PhObjectsFilterNode::~PhObjectsFilterNode() = default;

#define PH_FILTER_FIELD(Type, Name, SetType, member, property)                 \
  Type PhObjectsFilterNode::get##Name() const { return _impl->member; }        \
  void PhObjectsFilterNode::set##Name(SetType given) {                         \
    _impl->member = given;                                                     \
    notifyPropertyChanged(property);                                           \
  }
PH_FILTER_FIELD(bool, UseArea, bool, useArea, "useArea")
PH_FILTER_FIELD(PhVector2f, AreaMin, const PhVector2f &, areaMin, "areaMin")
PH_FILTER_FIELD(PhVector2f, AreaMax, const PhVector2f &, areaMax, "areaMax")
PH_FILTER_FIELD(const std::vector<std::shared_ptr<PhTrackingZoneResource>> &,
                Zones,
                const std::vector<std::shared_ptr<PhTrackingZoneResource>> &,
                zones, "zones")
PH_FILTER_FIELD(bool, OnlySeen, bool, onlySeen, "onlySeen")
PH_FILTER_FIELD(bool, Normalized, bool, normalized, "normalized")
#undef PH_FILTER_FIELD

float PhObjectsFilterNode::getMinAge() const { return _impl->minAge; }
void PhObjectsFilterNode::setMinAge(float seconds) {
  _impl->minAge = std::max(seconds, 0.0f);
  notifyPropertyChanged("minAge");
}
int PhObjectsFilterNode::getMaxObjects() const { return _impl->maxObjects; }
void PhObjectsFilterNode::setMaxObjects(int count) {
  _impl->maxObjects = std::max(count, 0);
  notifyPropertyChanged("maxObjects");
}

void PhObjectsFilterNode::onStart() {
  _impl->dwell.reset();
  _impl->lastNs = 0;
}

void PhObjectsFilterNode::process() {
  const auto in = findInput("frame")->value().getAs<PhObjectFrame>();
  if (!in)
    return;
  auto out = std::make_shared<PhObjectFrame>();
  out->stamp = in->stamp;

  const PhVector2f low(std::min(_impl->areaMin.x(), _impl->areaMax.x()),
                       std::min(_impl->areaMin.y(), _impl->areaMax.y()));
  const PhVector2f high(std::max(_impl->areaMin.x(), _impl->areaMax.x()),
                        std::max(_impl->areaMin.y(), _impl->areaMax.y()));
  std::vector<PhTrackingZone> zones;
  for (const auto &zone : _impl->zones)
    if (zone)
      zones.push_back(zone->getZone());

  for (const PhTrackedObject &object : in->objects) {
    if (_impl->useArea &&
        (object.position.x() < low.x() || object.position.x() > high.x() ||
         object.position.z() < low.y() || object.position.z() > high.y()))
      continue;
    if (!zones.empty() && !phZonesKeep(zones, object.position, false))
      continue;
    out->objects.push_back(object);
  }

  // How long since the last frame, from the frames' own times.
  const int64_t now = in->stamp.hostTimeNs;
  const float dt =
      _impl->lastNs && now > _impl->lastNs
          ? std::min(static_cast<float>(now - _impl->lastNs) / 1e9f,
                     kLongestStep)
          : 0.0f;
  _impl->lastNs = now;
  if (!zones.empty())
    _impl->dwell.update(out->objects, zones, dt);

  std::erase_if(out->objects, [&](const PhTrackedObject &object) {
    return object.age < _impl->minAge || (_impl->onlySeen && !object.seen);
  });
  if (_impl->maxObjects > 0 &&
      static_cast<int>(out->objects.size()) > _impl->maxObjects) {
    // The oldest: those a content has known longest stay where they are.
    std::stable_sort(out->objects.begin(), out->objects.end(),
                     [](const PhTrackedObject &a, const PhTrackedObject &b) {
                       return a.age > b.age;
                     });
    out->objects.resize(static_cast<size_t>(_impl->maxObjects));
  }

  const float spanX = high.x() - low.x();
  const float spanZ = high.y() - low.y();
  if (_impl->normalized && spanX > 0.0f && spanZ > 0.0f)
    for (PhTrackedObject &object : out->objects) {
      object.position = PhVector3f((object.position.x() - low.x()) / spanX,
                                   object.position.y(),
                                   (object.position.z() - low.y()) / spanZ);
      object.velocity =
          PhVector3f(object.velocity.x() / spanX, object.velocity.y(),
                     object.velocity.z() / spanZ);
      object.width /= spanX;
      object.depth /= spanZ;
    }

  findOutput("count")->setValue(static_cast<double>(out->objects.size()));
  findOutput("frame")->setValue(PhVariant(std::shared_ptr<PhObjectFrame>(out)));
}

PH_REGISTRATION {
  using N = PhObjectsFilterNode;
  PhType<N>("ObjectsFilterNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Objects Filter"))
      .property("useArea", &N::getUseArea, &N::setUseArea)
      .meta(PhMeta::Description, "Leave out what is outside the area.")
      .property("areaMin", &N::getAreaMin, &N::setAreaMin)
      .meta(PhMeta::Description, "x and z of one corner of the area.")
      .property("areaMax", &N::getAreaMax, &N::setAreaMax)
      .meta(PhMeta::Description, "x and z of the other corner.")
      .property("zones", &N::getZones, &N::setZones)
      .meta(PhMeta::RefElement, "TrackingZoneResource")
      .meta(PhMeta::Description,
            "Tracking zones: only what is in an Include one stays, nothing in "
            "an Exclude one, and each says which it is in and for how long.")
      .property("minAge", &N::getMinAge, &N::setMinAge)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds one has to have been followed before it is passed on.")
      .property("onlySeen", &N::getOnlySeen, &N::setOnlySeen)
      .meta(PhMeta::Description,
            "Leave out those only where they are expected to be, not seen.")
      .property("maxObjects", &N::getMaxObjects, &N::setMaxObjects)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "At most this many, the oldest first; 0 for all of them.")
      .property("normalized", &N::getNormalized, &N::setNormalized)
      .meta(PhMeta::Description,
            "Positions 0 to 1 across the area, and speeds and sizes as parts "
            "of it.");
}
