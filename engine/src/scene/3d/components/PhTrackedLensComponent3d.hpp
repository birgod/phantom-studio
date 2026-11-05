#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhTrackingDelayResource;
class PhDeviceResource;

// Turns the rings of this node's camera from a device's LensEncoder sensor: a
// tracked lens's zoom and focus. The camera looks through its Lens asset at
// where the encoder says, in place of its own zoom and focus, which stay as
// they were and are what is saved. Runs while the scene is stopped too, and
// holds the last reading when the device goes quiet.
class PH_API PhTrackedLensComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackedLensComponent3d();
  ~PhTrackedLensComponent3d() override;

  PhTrackedLensComponent3d(const PhTrackedLensComponent3d &) = delete;
  PhTrackedLensComponent3d &
  operator=(const PhTrackedLensComponent3d &) = delete;

  PhSharedRef<PhDeviceResource> getDevice() const;
  void setDevice(PhSharedRef<PhDeviceResource> device);
  // The device's LensEncoder sensor. Empty: its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  // How far behind now to read the encoder, in seconds. A lens has its own
  // delay, apart from the head's: see PhTrackedPoseComponent3d::getDelay.
  // Where the card's Apply Measured Delay takes its answer. Nothing follows it
  // by itself.
  PhSharedRef<PhTrackingDelayResource> getDelayMeter() const;
  void setDelayMeter(PhSharedRef<PhTrackingDelayResource> meter);
  double getDelay() const;
  void setDelay(double seconds);

  std::string getStatus() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
