#include "media/PhSensorPictureSource.hpp"

#include "core/PhImage.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "video/PhVideoFrame.hpp"

#include <mutex>

struct PhSensorPictureSource::Impl {
  std::weak_ptr<PhSensorSourceResource> device;
  std::string sensorName;

  mutable std::mutex mutex;
  std::shared_ptr<PhSensor> sensor; // what frame was made from
  uint64_t sensorCount = 0;
  PhVideoFrame frame;
  uint64_t published = 0;
};

PhSensorPictureSource::PhSensorPictureSource(
    std::weak_ptr<PhSensorSourceResource> device, std::string sensor)
    : _impl(std::make_unique<Impl>()) {
  _impl->device = std::move(device);
  _impl->sensorName = std::move(sensor);
}

PhSensorPictureSource::~PhSensorPictureSource() = default;

uint64_t PhSensorPictureSource::frameCount() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->published;
}

PhVideoFrame PhSensorPictureSource::acquireFrame() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto device = _impl->device.lock();
  if (!device)
    return _impl->frame;
  // Looked up each time: a device's sensors change with its settings.
  std::shared_ptr<PhSensor> sensor = pictureSensor(*device, _impl->sensorName);
  if (!sensor)
    return _impl->frame;

  const uint64_t count = sensor->frameCount();
  if (sensor == _impl->sensor && count == _impl->sensorCount)
    return _impl->frame;
  _impl->sensor = sensor;
  _impl->sensorCount = count;
  std::shared_ptr<const PhImage> picture = sensor->latestPicture();
  if (!picture)
    return _impl->frame;
  _impl->frame = phVideoFrameFromImage(std::move(picture));
  ++_impl->published;
  _impl->frame.sequence = count;
  _impl->frame.captureTimeNs = sensor->latestTimeNs();
  return _impl->frame;
}

std::shared_ptr<PhSensor>
PhSensorPictureSource::pictureSensor(const PhSensorSourceResource &device,
                                     const std::string &name) {
  for (const auto &sensor : device.getSensors())
    if (sensor->hasPicture() && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

std::string
PhSensorPictureSource::pictureSensorList(const PhSensorSourceResource &device) {
  std::string list;
  for (const auto &sensor : device.getSensors()) {
    if (!sensor->hasPicture())
      continue;
    if (!list.empty())
      list += '\n';
    list += sensor->name();
  }
  return list;
}
