#include "resource/cv/PhTrackingZoneResource.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhPaintMaskResource.hpp"

#include <algorithm>
#include <mutex>

struct PhTrackingZoneResource::Impl {
  mutable std::mutex mutex;
  PhTrackingZone zone;
  PhRef<PhPaintMaskResource> mask;
};

PhTrackingZoneResource::PhTrackingZoneResource()
    : _impl(std::make_unique<Impl>()) {}

PhTrackingZoneResource::~PhTrackingZoneResource() = default;

PhTrackingZone PhTrackingZoneResource::getZone() const {
  std::shared_ptr<PhPaintMaskResource> mask;
  PhTrackingZone zone;
  {
    std::lock_guard lock(_impl->mutex);
    zone = _impl->zone;
    mask = _impl->mask.shared();
  }
  // As it is painted now; the mask keeps its own lock.
  zone.mask = mask ? mask->acquireImage() : nullptr;
  return zone;
}

PhRef<PhPaintMaskResource> PhTrackingZoneResource::getMask() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->mask;
}

void PhTrackingZoneResource::setMask(PhRef<PhPaintMaskResource> mask) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->mask = std::move(mask);
  }
  notifyPropertyChanged("mask");
}

void PhTrackingZoneResource::setZone(const PhTrackingZone &zone) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->zone = zone;
  }
  notifyPropertyChanged();
}

#define PH_ZONE_FIELD(Type, Arg, Get, Set, field, property, fix)               \
  Type PhTrackingZoneResource::Get() const {                                   \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->zone.field;                                                  \
  }                                                                            \
  void PhTrackingZoneResource::Set(Arg value) {                                \
    Type fixed = value;                                                        \
    fix;                                                                       \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->zone.field == fixed)                                          \
        return;                                                                \
      _impl->zone.field = fixed;                                               \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }
PH_ZONE_FIELD(int, int, getNumber, setNumber, number, "number",
              fixed = std::max(fixed, 1))
PH_ZONE_FIELD(PhZoneShape, PhZoneShape, getShape, setShape, shape, "shape", )
PH_ZONE_FIELD(PhZoneUse, PhZoneUse, getUse, setUse, use, "use", )
PH_ZONE_FIELD(PhVector3f, const PhVector3f &, getPosition, setPosition,
              position, "position", )
PH_ZONE_FIELD(float, float, getYaw, setYaw, yaw, "yaw", )
PH_ZONE_FIELD(PhVector3f, const PhVector3f &, getSize, setSize, size, "size",
              fixed = PhVector3f(std::max(fixed.x(), 0.0f),
                                 std::max(fixed.y(), 0.0f),
                                 std::max(fixed.z(), 0.0f)))
PH_ZONE_FIELD(float, float, getRadius, setRadius, radius, "radius",
              fixed = std::max(fixed, 0.0f))
PH_ZONE_FIELD(float, float, getInnerRadius, setInnerRadius, innerRadius,
              "innerRadius", fixed = std::max(fixed, 0.0f))
PH_ZONE_FIELD(float, float, getHeight, setHeight, height, "height",
              fixed = std::max(fixed, 0.0f))
PH_ZONE_FIELD(float, float, getFromAngle, setFromAngle, fromAngle,
              "fromAngle", )
PH_ZONE_FIELD(float, float, getToAngle, setToAngle, toAngle, "toAngle", )
PH_ZONE_FIELD(float, float, getDwellTime, setDwellTime, dwellTime, "dwellTime",
              fixed = std::max(fixed, 0.0f))
#undef PH_ZONE_FIELD

bool PhTrackingZoneResource::isBox() const {
  return getShape() == PhZoneShape::Box;
}
bool PhTrackingZoneResource::isRing() const {
  return getShape() == PhZoneShape::Cylinder;
}

PH_REGISTRATION {
  PhEnum<PhZoneShape>("ZoneShape")
      .module("CV")
      .value("Box", PhZoneShape::Box)
      .value("Cylinder", PhZoneShape::Cylinder);
  PhEnum<PhZoneUse>("ZoneUse")
      .module("CV")
      .value("Include", PhZoneUse::Include)
      .value("Exclude", PhZoneUse::Exclude);

  using R = PhTrackingZoneResource;
  PhType<R>("TrackingZoneResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "box")
      .type_meta("label", std::string("Tracking Zone"))
      .property("number", &R::getNumber, &R::setNumber)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "What an object in it is said to be in. Several zones may share a "
            "number.")
      .property("use", &R::getUse, &R::setUse)
      .meta(PhMeta::Description,
            "Include: what is tracked is within one of these (when a tracker "
            "has any), and an object in one is said to be in it. Exclude: what "
            "is in it is left out -- a door, a fan, a plinth.")
      .property("shape", &R::getShape, &R::setShape)
      .meta(PhMeta::Description,
            "A box, or a ring round a point -- a pillar, a round screen.")
      .property("position", &R::getPosition, &R::setPosition)
      .meta(PhMeta::Description,
            "Its middle on the floor and its bottom: x, the height it starts "
            "at, and z, in metres.")
      .property("yaw", &R::getYaw, &R::setYaw)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How it is turned, in degrees: 0 has its depth along +z, and yaw "
            "turns that towards +x.")
      .readonly_property("isBox", &R::isBox)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isRing", &R::isRing)
      .meta(PhMeta::EditorVisible, false)
      .property("size", &R::getSize, &R::setSize)
      .meta(PhMeta::EditorVisibleWhen, "isBox")
      .meta(PhMeta::Description,
            "Across x, how high and across z, in metres (its own axes).")
      .property("radius", &R::getRadius, &R::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "isRing")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How far out the ring reaches, in metres.")
      .property("innerRadius", &R::getInnerRadius, &R::setInnerRadius)
      .meta(PhMeta::EditorVisibleWhen, "isRing")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Where it starts, in metres: the pillar's own radius, so the "
            "pillar is not a thing.")
      .property("height", &R::getHeight, &R::setHeight)
      .meta(PhMeta::EditorVisibleWhen, "isRing")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How high, in metres.")
      .property("fromAngle", &R::getFromAngle, &R::setFromAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "isRing")
      .meta(PhMeta::Description,
            "Where round it starts, in degrees: 0 along its +z, growing "
            "towards +x. The same as To Angle is all the way round.")
      .property("toAngle", &R::getToAngle, &R::setToAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "isRing")
      .meta(PhMeta::Description, "Where round it ends, in degrees.")
      .property("mask", &R::getMask, &R::setMask)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A Paint Mask laid over it, its top at the far end: only where it "
            "is painted white holds. A shape drawn by hand.")
      .property("dwellTime", &R::getDwellTime, &R::setDwellTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Seconds in it, without leaving, before an object is dwelling "
            "there (an Object Sensor's dwelled). 0: never.");
}
