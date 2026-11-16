#pragma once

#include "device/ptz/PhPtzCamera.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

// A pan-tilt-zoom camera as a device asset. Everything every head needs is
// here, written once; a plugin derives a type per protocol (VISCA,
// Panasonic's) with its settings as properties and implements openCamera().
//
// Sensors:
//   "Pose"  where the head points, in a scene's axes from the head's own
//           origin: a Tracked Pose turns a node with it
//   "Lens"  its zoom, focus and iris rings, 0 to 1: a Tracked Lens turns a
//           camera's
// Actuators:
//   "Pan", "Tilt"             Position, radians: go there
//   "Pan Speed", "Tilt Speed" Velocity, radians a second: turn at that, 0 stops
//   "Zoom", "Focus", "Iris"   Level: the ring's position
//   "Auto Focus"              Switch
//
// Pan is positive to the right and tilt upwards. A speed must be commanded
// again within half a second or the head stops -- a commander that hangs must
// not leave it turning.
//
// While anything uses the asset a thread asks the head where it is, round after
// round, and sends what was commanded in between. A head that stops answering
// is asked again a second later; nothing else has to restart it.
class PH_API PhPtzCameraResource : public PhDeviceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPtzCameraResource();
  ~PhPtzCameraResource() override;

protected:
  // Open a link to the head, on the device's thread. Null with the reason in
  // `why` when it cannot now; it is asked again after a second, and the reason
  // is logged once. A derived type reads its own settings here, so keeps them
  // safe to read from another thread. May throw.
  virtual std::unique_ptr<PhPtzCamera> openCamera(std::string &why) = 0;

  // The thread and the retries are the device's (PhDeviceResource): a setting
  // of the derived type that changes the link calls restartDriver(), its
  // destructor stopDriver(). The status says how often the head answers.
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::seconds(2);
  }
  void onDisable() override;
};
