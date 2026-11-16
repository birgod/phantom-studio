#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// What a device does on request -- read a card's memory, home an axis, run a
// calibration -- as opposed to what it measures on its own (PhSensor). A
// sensor is one-way and can be read by anyone at any time; a service is asked,
// does something, and answers, so it is an interface of its own per kind.
//
// The engine defines the kinds (PhRfidAccess is one) and the plugin that
// drives the hardware implements them; consumers find one on a device by kind
// and name (PhSensorSourceResource::findService) and never learn what the
// hardware is.
class PH_API PhDeviceService {
public:
  PhDeviceService(std::string kind, std::string name)
      : _kind(std::move(kind)), _name(std::move(name)) {}
  virtual ~PhDeviceService() = default;

  PhDeviceService(const PhDeviceService &) = delete;
  PhDeviceService &operator=(const PhDeviceService &) = delete;

  // Which interface this is ("rfidAccess"), as each interface's kKind says.
  const std::string &kind() const { return _kind; }
  // The plugin's name for it, unique within its device.
  const std::string &name() const { return _name; }

private:
  std::string _kind;
  std::string _name;
};

// Downcast by kind. The kind is checked rather than the C++ type, so a service
// made in a plugin's module converts the same as one made here.
template <typename S>
std::shared_ptr<S>
phServiceCast(const std::shared_ptr<PhDeviceService> &service) {
  if (!service || service->kind() != S::kKind)
    return nullptr;
  return std::static_pointer_cast<S>(service);
}
