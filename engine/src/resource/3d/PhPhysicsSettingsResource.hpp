#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

// Base for a physics backend's own tuning (solver choice, iteration counts,
// tolerances -- whatever one engine exposes and another has no equivalent for).
//
// It carries nothing itself: the point is that a world can hold settings the
// engine does not have to understand. A provider ships a subclass with its own
// reflected properties, so the property panel and serialization pick them up
// automatically and no backend vocabulary leaks into the core.
//
// Values every backend can honour belong on PhPhysicsWorldComponent3d instead.
class PH_API PhPhysicsSettingsResource : public PhResource {
public:
  PhPhysicsSettingsResource() = default;
  ~PhPhysicsSettingsResource() override = default;

  PhPhysicsSettingsResource(const PhPhysicsSettingsResource &) = delete;
  PhPhysicsSettingsResource &
  operator=(const PhPhysicsSettingsResource &) = delete;
};
