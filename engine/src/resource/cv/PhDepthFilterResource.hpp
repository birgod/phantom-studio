#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

// A depth camera's depth, cleaned so its points hold still (PhDepthFilter):
// readings hanging between surfaces are dropped, the rest are smoothed over
// time without trailing what moves, and dropouts are held for a few frames.
// Publishes "Depth" as the camera does -- the same lens, registered colour and
// pose -- so whatever reads a depth camera reads this in its place.
class PH_API PhDepthFilterResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDepthFilterResource();
  ~PhDepthFilterResource() override;

  PhRef<PhSensorSourceResource> getSource() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  // The source's depth sensor; empty, its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  int getMinSupport() const;
  void setMinSupport(int neighbours);
  float getEdgeTolerance() const;
  void setEdgeTolerance(float fraction);
  float getSmoothing() const;
  void setSmoothing(float amount);
  float getMotionTolerance() const;
  void setMotionTolerance(float fraction);
  int getHoldFrames() const;
  void setHoldFrames(int frames);

protected:
  void onEnable() override;
  void onDisable() override;
};
