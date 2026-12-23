#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A device with knobs, faders or keys, each of which can set a property: the
// property's expression reads it as it reads a property of an object,
//
//   mix(0, 10, @Faders.cc21_ch1)
//
// where Faders is the asset, and what follows the name the device has for the
// control. It is 0 at one end and 1 at the other. The device runs while a scene
// that reads it plays (PhExpressionRunner).
//
// Which control is which is learned: whoever asks watches lastMoved().
class PH_API PhControlDeviceResource
    : public PhDeviceResource,
      public std::enable_shared_from_this<PhControlDeviceResource> {
public:
  PhControlDeviceResource();
  ~PhControlDeviceResource() override;

  // All from any thread.

  // Whether it could have a control of that name, moved or not.
  virtual bool hasControl(const std::string &name) const = 0;
  // Where it is; nothing until it has moved, since a device seldom says before.
  virtual std::optional<double> controlValue(const std::string &name) const = 0;

  struct Moved {
    std::string name; // empty when none has yet
    uint64_t count = 0;
  };
  // The control last moved or pressed (not let go), and how often any was.
  virtual Moved lastMoved() const = 0;

  // The ones there are.
  static std::vector<std::shared_ptr<PhControlDeviceResource>> all();
  static std::shared_ptr<PhControlDeviceResource> withId(const std::string &id);
};
