#pragma once

#include "PhApi.hpp"
#include "PhMediaResource.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhDeviceResource;

// One image sensor of a device, as a media input: what puts a sensor's picture
// wherever a camera's can go -- a Media Player in a 2D scene, a Media Texture
// on a sprite or a 3D material, the webcam-style graph nodes. Everything that
// takes a PhMediaResource takes this, with no sensor knowledge of its own.
//
// Any sensor with a picture to show (PhSensor::latestPicture) will do. A
// camera shows as it is (expanded to RGBA8, which media sources promise). A
// depth sensor is shown as colour, near warm and far cool, over [minDepth,
// maxDepth]; the measurement itself stays on the device for the consumers
// that want metres (the Depth Sensor node, the 3D view). A plugin's kind with
// a picture shows the picture it gives.
//
// Live: there is only "now", so every consumer shares one source, and the
// device streams while any of them is in use.
class PH_API PhSensorVideoResource : public PhMediaResource {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  PhSensorVideoResource();
  ~PhSensorVideoResource() override;

  PhSensorVideoResource(const PhSensorVideoResource &) = delete;
  PhSensorVideoResource &operator=(const PhSensorVideoResource &) = delete;

  PhSharedRef<PhDeviceResource> getDevice() const;
  void setDevice(PhSharedRef<PhDeviceResource> device);

  // Which sensor of the device, by name: any with a picture. Empty picks the
  // first such the device declares.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  // The device's sensors with a picture, one name per line (options_method).
  std::string getSensorListStr() const;

  float getMinDepth() const;
  void setMinDepth(float metres);
  float getMaxDepth() const;
  void setMaxDepth(float metres);

  std::shared_ptr<PhMediaSource> openSource() override;
  bool isPositioned() const override { return false; }

protected:
  void onEnable() override;
  void onDisable() override;
};
