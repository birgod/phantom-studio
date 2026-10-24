#include "PhSensorVideoResource.hpp"
#include "PhImage.hpp"
#include "PhMediaSource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhDeviceResource.hpp"
#include <algorithm>
#include <mutex>

namespace {

// The sensor the picture comes from: any with one to show (a camera, depth
// as colour, or a plugin's kind that has a picture), by name; with no name,
// the first the device declares.
std::shared_ptr<PhSensor> pictureSensor(const PhDeviceResource &device,
                                        const std::string &name) {
  for (const auto &sensor : device.getSensors())
    if (sensor->hasPicture() && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

// The resource's settings as the source reads them. Shared rather than owned
// by either: the source can outlive the resource in a consumer's hands, and
// then simply has nothing to show.
struct Settings {
  std::mutex mutex;
  std::shared_ptr<PhDeviceResource> device;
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
    std::shared_ptr<PhDeviceResource> device;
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

    std::shared_ptr<PhSensor> sensor = pictureSensor(*device, name);
    if (!sensor)
      return _frame;

    const uint64_t count = sensor->frameCount();
    if (sensor == _sensor && count == _sensorCount && revision == _revision)
      return _frame;

    PhSensorViewParams params;
    params.minDepth = minDepth;
    params.maxDepth = maxDepth;
    std::shared_ptr<const PhImage> picture = sensor->latestPicture(params);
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
  PhResourceRef<PhDeviceResource> device;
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

PhSharedRef<PhDeviceResource> PhSensorVideoResource::getDevice() const {
  return _impl->device.shared();
}

void PhSensorVideoResource::setDevice(
    PhSharedRef<PhDeviceResource> device) {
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
  std::string list;
  for (const auto &sensor : device->getSensors()) {
    if (!sensor->hasPicture())
      continue;
    if (!list.empty())
      list += '\n';
    list += sensor->name();
  }
  return list;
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
      .type_meta(PhMeta::Category, "Device")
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
