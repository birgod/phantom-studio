#pragma once

#include <PhComponent3d.hpp>
#include <PhRef.hpp>
#include <memory>

class PhOpenXrDeviceResource;

// Shows this scene in a headset. The node is where the wearer's tracking origin
// stands in the scene (the floor, under a room-scale runtime): the eyes are
// drawn from there, and moving it moves the wearer. It needs no camera.
class PhOpenXrViewComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpenXrViewComponent3d();
  ~PhOpenXrViewComponent3d() override;

  PhSharedRef<PhOpenXrDeviceResource> getDevice() const;
  void setDevice(PhSharedRef<PhOpenXrDeviceResource> device);
  float getNearPlane() const;
  void setNearPlane(float nearPlane);
  float getFarPlane() const;
  void setFarPlane(float farPlane);
  std::string getStatus() const;

  void onUpdateContent() override;
  bool hasLiveContent() const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
