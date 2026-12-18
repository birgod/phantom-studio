#pragma once

#include "media/PhMediaSource.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;
class PhSensor;

// One sensor of a device, read as a media source: what lets a device go
// wherever a movie can -- a Media Player in 2D or 3D, a Media Texture on a
// sprite or a material. PhMediaPlayback builds one when its source is a device.
//
// Any sensor with a picture to show (PhSensor::latestPicture) will do. A
// camera shows as it is (expanded to RGBA8, which media sources promise); a
// depth sensor as colour, near warm and far cool, over the image's own range;
// a plugin's kind with a picture shows the picture it gives. The measurement
// itself stays on the device for the consumers that want it.
//
// Live: only "now", nothing to position. The device streams while whoever
// holds this holds the device's enable claim.
class PH_API PhSensorPictureSource : public PhMediaSource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `sensor` by name; empty is the first with a picture the device declares.
  PhSensorPictureSource(std::weak_ptr<PhSensorSourceResource> device,
                        std::string sensor);
  ~PhSensorPictureSource() override;

  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }

  uint64_t frameCount() const override;
  PhVideoFrame acquireFrame() override;

  // The device's sensor called `name` that has a picture; with an empty name
  // the first such. Null when there is none.
  static std::shared_ptr<PhSensor>
  pictureSensor(const PhSensorSourceResource &device, const std::string &name);
  // The names of the device's sensors with a picture, one per line
  // (PhMeta::OptionsMethod).
  static std::string pictureSensorList(const PhSensorSourceResource &device);
};
