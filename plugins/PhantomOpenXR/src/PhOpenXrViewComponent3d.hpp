#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>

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

  PhRef<PhOpenXrDeviceResource> getDevice() const;
  void setDevice(PhRef<PhOpenXrDeviceResource> device);
  float getNearPlane() const;
  void setNearPlane(float nearPlane);
  float getFarPlane() const;
  void setFarPlane(float farPlane);
  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  bool hasLiveContent() const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
