#pragma once

#include "core/PhRef.hpp"
#include "cv/PhObjectTracking.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhPaintMaskResource;

// A part of a tracked floor or plane that means something, as an asset: a box
// or a ring (round a pillar), that either holds what is tracked or leaves it
// out (PhTrackingZone). An Object Tracker or a Point Cloud Tracker lists the
// zones it uses; one zone can serve several, and a 2D scanner's tracker asks
// only of its plane.
//
// An object in an Include zone is said to be in it by its number, where in it
// (0 to 1 each way), for how long, and whether that is the zone's dwell time.
class PH_API PhTrackingZoneResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackingZoneResource();
  ~PhTrackingZoneResource() override;

  // All of it at once, from any thread: what a tracker reads each step.
  PhTrackingZone getZone() const;
  void setZone(const PhTrackingZone &zone);

  int getNumber() const;
  void setNumber(int number);
  PhZoneShape getShape() const;
  void setShape(PhZoneShape shape);
  PhZoneUse getUse() const;
  void setUse(PhZoneUse use);
  PhVector3f getPosition() const;
  void setPosition(const PhVector3f &position);
  float getYaw() const;
  void setYaw(float degrees);
  PhVector3f getSize() const;
  void setSize(const PhVector3f &size);
  float getRadius() const;
  void setRadius(float metres);
  float getInnerRadius() const;
  void setInnerRadius(float metres);
  float getHeight() const;
  void setHeight(float metres);
  float getFromAngle() const;
  void setFromAngle(float degrees);
  float getToAngle() const;
  void setToAngle(float degrees);
  float getDwellTime() const;
  void setDwellTime(float seconds);
  // A painted picture laid over it: only its white part holds.
  PhRef<PhPaintMaskResource> getMask() const;
  void setMask(PhRef<PhPaintMaskResource> mask);
  bool isBox() const;
  bool isRing() const;
};
