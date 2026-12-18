#include "PhFtdiHeaderResource.hpp"

#include <reflection/PhReflection.hpp>
#include "PhFtdiProvider.hpp"

#include <algorithm>

PhFtdiHeaderResource::PhFtdiHeaderResource()
    : _provider(PhFtdiProvider::shared()) {}

PhFtdiHeaderResource::~PhFtdiHeaderResource() { closePins(); }

std::string PhFtdiHeaderResource::device() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _device;
}

void PhFtdiHeaderResource::setDevice(const std::string &id) {
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_device == id)
      return;
    _device = id;
  }
  pinsChanged();
  notifyPropertyChanged("device");
}

std::string PhFtdiHeaderResource::deviceOptions() const {
  std::string list;
  for (const PhFtdiDeviceInfo &device : _provider->devices()) {
    if (!list.empty())
      list += '\n';
    list += device.id() + "\t" + phFtdiDeviceName(device);
  }
  return list;
}

std::string PhFtdiHeaderResource::resolved() const {
  const std::string wanted = device();
  const std::vector<PhFtdiDeviceInfo> devices = _provider->devices();
  if (wanted.empty())
    return devices.empty() ? std::string{} : devices.front().id();
  // Any name the part can be read by, so a description or a "vid:pid" typed
  // in by hand finds it as well as the id the dropdown stores.
  const auto it = std::find_if(
      devices.begin(), devices.end(),
      [&](const PhFtdiDeviceInfo &d) { return phFtdiMatches(d, wanted); });
  return it != devices.end() ? it->id() : std::string{};
}

std::vector<PhPinInfo> PhFtdiHeaderResource::pinMap() const {
  const std::string id = resolved();
  return id.empty() ? std::vector<PhPinInfo>{} : _provider->pinMap(id);
}

std::unique_ptr<PhGpioLine>
PhFtdiHeaderResource::openGpio(int pin, const PhGpioConfig &config) {
  const std::string id = resolved();
  return id.empty() ? nullptr : _provider->openGpio(id, pin, config);
}

std::unique_ptr<PhI2cBus>
PhFtdiHeaderResource::openI2c(const PhI2cConfig &config) {
  const std::string id = resolved();
  return id.empty() ? nullptr : _provider->openI2c(id, config);
}

std::unique_ptr<PhSpiBus>
PhFtdiHeaderResource::openSpi(const PhSpiConfig &config) {
  const std::string id = resolved();
  return id.empty() ? nullptr : _provider->openSpi(id, config);
}

void PhFtdiHeaderResource::onEnable() {
  // A cable plugged in after the last scan is looked for once, now that it is
  // wanted -- not every time something asks, since a scan opens every part.
  if (resolved().empty())
    _provider->rescan();
  PhPinHeaderResource::onEnable();
}

PH_REGISTRATION {
  PhType<PhFtdiHeaderResource>("FtdiHeaderResource")
      .module("FTDI")
      .constructor<>()
      .base_class<PhPinHeaderResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("deviceOptions", &PhFtdiHeaderResource::deviceOptions)
      .method("pinOptions",
              static_cast<std::string (PhFtdiHeaderResource::*)() const>(
                  &PhFtdiHeaderResource::pinOptions))
      .property("device", &PhFtdiHeaderResource::device,
                &PhFtdiHeaderResource::setDevice)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "Which FTDI part. Empty takes the first one attached.");
}
