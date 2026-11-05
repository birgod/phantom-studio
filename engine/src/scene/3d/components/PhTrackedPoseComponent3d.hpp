#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhTrackingDelayResource;
class PhDeviceResource;

// Keeps this node where a device's Pose sensor says: a camera on a tracked
// head, a prop, a headset. The pose is the node's local one, so its parent
// stands for the tracker's origin in the scene, and something offset from what
// is tracked goes on a child.
//
// Laid over the node (PhPoseOverride3d): what is saved is where it was left,
// and following a tracker does not edit the scene. Runs while the scene is
// stopped too, and holds the last pose when the device goes quiet.
class PH_API PhTrackedPoseComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackedPoseComponent3d();
  ~PhTrackedPoseComponent3d() override;

  PhTrackedPoseComponent3d(const PhTrackedPoseComponent3d &) = delete;
  PhTrackedPoseComponent3d &
  operator=(const PhTrackedPoseComponent3d &) = delete;

  PhSharedRef<PhDeviceResource> getDevice() const;
  void setDevice(PhSharedRef<PhDeviceResource> device);
  // The device's Pose sensor. Empty: its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  // How far behind now to read the tracker, in seconds. 0 is the newest sample
  // as it stands; more than a sample's time reads between samples, smoothly. In
  // a scene with a plate (PhScene3d::getPlate) it is behind that frame's time
  // instead: how much sooner the tracker hears of a moment than the picture of
  // it arrives.
  // Where the card's Apply Measured Delay takes its answer. Nothing follows it
  // by itself.
  PhSharedRef<PhTrackingDelayResource> getDelayMeter() const;
  void setDelayMeter(PhSharedRef<PhTrackingDelayResource> meter);
  double getDelay() const;
  void setDelay(double seconds);

  std::string getStatus() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void peelPose() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
