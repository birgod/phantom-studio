#include "PhSensorVideoResource.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhMediaSource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhSensorDeviceResource.hpp"
#include "PhSensorOps.hpp"
#include <algorithm>
#include <mutex>

namespace {

// The resource's settings as the source reads them. Shared rather than owned
// by either: the source can outlive the resource in a consumer's hands, and
// then simply has nothing to show.
struct Settings {
  std::mutex mutex;
  std::shared_ptr<PhSensorDeviceResource> device;
  std::string sensor;
  float minDepth = 0.2f;
  float maxDepth = 4.0f;
  uint64_t revision = 0; // bumped on every change, so the picture is redone
};

class SensorVideoSource : public PhMediaSource {
public:
  explicit SensorVideoSource(std::shared_ptr<Settings> settings)
      : _settings(std::move(settings)) {}

  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }

  uint64_t frameCount() const override {
    std::lock_guard<std::mutex> lock(_mutex);
    return _published;
  }

  PhVideoFrame acquireFrame() override {
    std::shared_ptr<PhSensorDeviceResource> device;
    std::string name;
    float minDepth, maxDepth;
    uint64_t revision;
    {
      std::lock_guard<std::mutex> lock(_settings->mutex);
      device = _settings->device;
      name = _settings->sensor;
      minDepth = _settings->minDepth;
      maxDepth = _settings->maxDepth;
      revision = _settings->revision;
    }

    std::lock_guard<std::mutex> lock(_mutex);
    if (!device)
      return _frame;

    // A camera by that name, else a depth sensor by it; with no name, the
    // first camera, else the first depth sensor.
    std::shared_ptr<PhSensor> sensor =
        device->findSensor(PhSensorType::Camera, name);
    if (!sensor)
      sensor = device->findSensor(PhSensorType::Depth, name);
    if (!sensor)
      return _frame;

    const uint64_t count = sensor->frameCount();
    if (sensor == _sensor && count == _sensorCount && revision == _revision)
      return _frame;

    std::shared_ptr<const PhImage> picture;
    if (auto camera = phSensorCast<PhCameraSensor>(sensor)) {
      if (auto frame = camera->latest(); frame && frame->image)
        picture = frame->image->format() == PhPixelFormat::RGBA8
                      ? frame->image
                      : PhImageOps::convert(*frame->image, PhPixelFormat::RGBA8);
    } else if (auto depth = phSensorCast<PhDepthSensor>(sensor)) {
      if (auto frame = depth->latest(); frame && frame->depth)
        picture = PhSensorOps::colorizeDepth(*frame->depth, minDepth, maxDepth);
    }
    _sensor = sensor;
    _sensorCount = count;
    _revision = revision;
    if (!picture)
      return _frame;
    _frame = phVideoFrameFromImage(std::move(picture));
    ++_published;
    return _frame;
  }

private:
  std::shared_ptr<Settings> _settings;

  mutable std::mutex _mutex;
  std::shared_ptr<PhSensor> _sensor; // what _frame was made from
  uint64_t _sensorCount = 0;
  uint64_t _revision = 0;
  PhVideoFrame _frame;
  uint64_t _published = 0;
};

} // namespace

struct PhSensorVideoResource::Impl {
  PhResourceRef<PhSensorDeviceResource> device;
  std::string sensor;
  float minDepth = 0.2f;
  float maxDepth = 4.0f;

  std::shared_ptr<Settings> settings = std::make_shared<Settings>();
  std::shared_ptr<SensorVideoSource> source;

  void publish() {
    std::lock_guard<std::mutex> lock(settings->mutex);
    settings->device = device.shared();
    settings->sensor = sensor;
    settings->minDepth = minDepth;
    settings->maxDepth = maxDepth;
    ++settings->revision;
  }
};

PhSensorVideoResource::PhSensorVideoResource()
    : _impl(std::make_shared<Impl>()) {}

PhSensorVideoResource::~PhSensorVideoResource() { disable(); }

PhSharedRef<PhSensorDeviceResource> PhSensorVideoResource::getDevice() const {
  return _impl->device.shared();
}

void PhSensorVideoResource::setDevice(
    PhSharedRef<PhSensorDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->publish();
  notifyPropertyChanged("device");
}

const std::string &PhSensorVideoResource::getSensor() const {
  return _impl->sensor;
}

void PhSensorVideoResource::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  _impl->publish();
  notifyPropertyChanged("sensor");
}

std::string PhSensorVideoResource::getSensorListStr() const {
  auto *device = _impl->device.get();
  if (!device)
    return {};
  std::string list = device->getSensorListStr(PhSensorType::Camera);
  const std::string depth = device->getSensorListStr(PhSensorType::Depth);
  if (!list.empty() && !depth.empty())
    list += '\n';
  return list + depth;
}

float PhSensorVideoResource::getMinDepth() const { return _impl->minDepth; }

void PhSensorVideoResource::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->minDepth == metres)
    return;
  _impl->minDepth = metres;
  _impl->publish();
  notifyPropertyChanged("minDepth");
}

float PhSensorVideoResource::getMaxDepth() const { return _impl->maxDepth; }

void PhSensorVideoResource::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDepth == metres)
    return;
  _impl->maxDepth = metres;
  _impl->publish();
  notifyPropertyChanged("maxDepth");
}

std::shared_ptr<PhMediaSource> PhSensorVideoResource::openSource() {
  return _impl->source;
}

void PhSensorVideoResource::onEnable() {
  // Using the picture is using the device: it streams while this is in use.
  _impl->device.setActive(true);
  _impl->publish();
  _impl->source = std::make_shared<SensorVideoSource>(_impl->settings);
}

void PhSensorVideoResource::onDisable() {
  _impl->source.reset();
  _impl->device.setActive(false);
}

PH_REGISTRATION {
  PhType<PhSensorVideoResource>("SensorVideoResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhMediaResource>()
      .type_meta(PhMeta::Category, "Sensor")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .property("device", &PhSensorVideoResource::getDevice,
                &PhSensorVideoResource::setDevice)
      .method("getSensorListStr", &PhSensorVideoResource::getSensorListStr)
      .property(
          "sensor",
          [](const PhSensorVideoResource &r) { return r.getSensor(); },
          [](PhSensorVideoResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .property("minDepth", &PhSensorVideoResource::getMinDepth,
                &PhSensorVideoResource::setMinDepth)
      .property("maxDepth", &PhSensorVideoResource::getMaxDepth,
                &PhSensorVideoResource::setMaxDepth);
}
