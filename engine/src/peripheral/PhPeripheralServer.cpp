#include "PhPeripheralServer.hpp"
#include "PhMockPeripheralProvider.hpp"
#include "PhPeripheralProvider.hpp"
#include "PhReflection.hpp"
#include <map>
#include <mutex>
#include <tuple>
#include <utility>

namespace {

// "mock:board" -> ("mock", "board"). Split at the first colon only: a
// provider-local id may contain one of its own (an MFRC522 names the SPI header
// it is wired to). Composing and splitting happen here and nowhere else -- a
// provider only ever sees its own local ids.
std::pair<std::string, std::string> splitDeviceId(const std::string &id) {
  const size_t colon = id.find(':');
  if (colon == std::string::npos)
    return {};
  return {id.substr(0, colon), id.substr(colon + 1)};
}

} // namespace

struct PhPeripheralServer::Impl {
  mutable std::mutex mutex;
  // Ordered so listDevices() answers the same way twice; the dropdown and the
  // "only device there is" rule both read it.
  std::map<std::string, std::shared_ptr<PhPeripheralProvider>> providers;

  // Open handles, keyed by the device they live on as well as the line/bus.
  // The device is part of every key for the reason it is part of every call:
  // two headers both have a pin 17, and holding one must not hold the other.
  std::map<std::pair<std::string, int>, std::unique_ptr<PhGpioLine>> lines;
  std::map<std::pair<std::string, int>, std::unique_ptr<PhPwmChannel>> pwm;
  std::map<std::pair<std::string, int>, std::unique_ptr<PhI2cBus>> i2c;
  std::map<std::tuple<std::string, int, int>, std::unique_ptr<PhSpiBus>> spi;

  void clearHandles() {
    spi.clear();
    i2c.clear();
    pwm.clear();
    lines.clear();
  }

  // Drop every handle on a device of `providerName`. Called before the provider
  // goes: a handle is that module's object, and its device is about to stop
  // existing either way.
  void clearHandlesOf(const std::string &providerName) {
    const auto belongs = [&providerName](const std::string &deviceId) {
      return splitDeviceId(deviceId).first == providerName;
    };
    std::erase_if(spi, [&](const auto &entry) {
      return belongs(std::get<0>(entry.first));
    });
    std::erase_if(
        i2c, [&](const auto &entry) { return belongs(entry.first.first); });
    std::erase_if(
        pwm, [&](const auto &entry) { return belongs(entry.first.first); });
    std::erase_if(
        lines, [&](const auto &entry) { return belongs(entry.first.first); });
  }

  // The provider owning `deviceId`, and the id as that provider knows it.
  std::pair<PhPeripheralProvider *, std::string>
  resolveProvider(const std::string &deviceId) const {
    const auto [providerName, localId] = splitDeviceId(deviceId);
    if (providerName.empty())
      return {nullptr, {}};
    auto it = providers.find(providerName);
    if (it == providers.end())
      return {nullptr, {}};
    return {it->second.get(), localId};
  }

  std::vector<PhPeripheralDeviceInfo> devicesLocked() const {
    std::vector<PhPeripheralDeviceInfo> devices;
    for (const auto &[providerName, provider] : providers) {
      for (PhPeripheralDeviceInfo info : provider->listDevices()) {
        info.provider = providerName;
        info.id = providerName + ":" + info.id;
        devices.push_back(std::move(info));
      }
    }
    return devices;
  }
};

PhPeripheralServer::PhPeripheralServer() : _impl(std::make_unique<Impl>()) {}
PhPeripheralServer::~PhPeripheralServer() { finalize(); }

bool PhPeripheralServer::initialize() {
  // Always have a working backend so graphs run on a desktop with no hardware.
  // A hardware plugin registers its own provider later and both stay live.
  registerProvider(std::make_shared<PhMockPeripheralProvider>());
  return true;
}

void PhPeripheralServer::finalize() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->clearHandles(); // release every held device before their provider
  _impl->providers.clear();
}

void PhPeripheralServer::registerProvider(
    const std::shared_ptr<PhPeripheralProvider> &provider) {
  if (!provider)
    return;
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const std::string name = provider->name();
  // Replacing a name replaces its devices; handles opened on the old ones are
  // handles nobody is looking after.
  if (_impl->providers.contains(name))
    _impl->clearHandlesOf(name);
  _impl->providers[name] = provider;
}

void PhPeripheralServer::unregisterProvider(const std::string &name) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->clearHandlesOf(name);
  _impl->providers.erase(name);
}

bool PhPeripheralServer::hasProvider(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->providers.contains(name);
}

std::vector<std::string> PhPeripheralServer::getProviderNames() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &[name, provider] : _impl->providers)
    names.push_back(name);
  return names;
}

std::vector<PhPeripheralDeviceInfo> PhPeripheralServer::listDevices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->devicesLocked();
}

PhPeripheralDeviceInfo
PhPeripheralServer::getDevice(const std::string &deviceId) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (PhPeripheralDeviceInfo &info : _impl->devicesLocked())
    if (info.id == deviceId)
      return std::move(info);
  return {};
}

std::string
PhPeripheralServer::resolveDevice(const std::string &deviceId) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const std::vector<PhPeripheralDeviceInfo> devices = _impl->devicesLocked();
  if (deviceId.empty())
    return devices.size() == 1 ? devices.front().id : std::string{};
  for (const PhPeripheralDeviceInfo &info : devices)
    if (info.id == deviceId)
      return deviceId;
  return {};
}

bool PhPeripheralServer::acquireGpio(const std::string &device, int pin,
                                     const PhGpioConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const auto key = std::make_pair(device, pin);
  if (_impl->lines.contains(key))
    return false; // exclusive: already held
  const auto [provider, localId] = _impl->resolveProvider(device);
  if (!provider)
    return false;
  auto line = provider->openGpio(localId, pin, config);
  if (!line)
    return false;
  _impl->lines.emplace(key, std::move(line));
  return true;
}

void PhPeripheralServer::releaseGpio(const std::string &device, int pin) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->lines.erase(std::make_pair(device, pin));
}

bool PhPeripheralServer::isGpioAcquired(const std::string &device,
                                        int pin) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->lines.contains(std::make_pair(device, pin));
}

bool PhPeripheralServer::writeGpio(const std::string &device, int pin,
                                   bool level) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->lines.find(std::make_pair(device, pin));
  if (it == _impl->lines.end())
    return false;
  return it->second->write(level);
}

bool PhPeripheralServer::readGpio(const std::string &device, int pin,
                                  bool &level) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->lines.find(std::make_pair(device, pin));
  if (it == _impl->lines.end())
    return false;
  return it->second->read(level);
}

bool PhPeripheralServer::acquirePwm(const std::string &device, int pin,
                                    const PhPwmConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const auto key = std::make_pair(device, pin);
  if (_impl->pwm.contains(key))
    return false; // exclusive: already held
  const auto [provider, localId] = _impl->resolveProvider(device);
  if (!provider)
    return false;
  auto channel = provider->openPwm(localId, pin, config);
  if (!channel)
    return false; // the device has no PWM for this pin
  channel->enable(true);
  _impl->pwm.emplace(key, std::move(channel));
  return true;
}

void PhPeripheralServer::releasePwm(const std::string &device, int pin) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->pwm.erase(std::make_pair(device, pin));
}

bool PhPeripheralServer::isPwmAcquired(const std::string &device,
                                       int pin) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->pwm.contains(std::make_pair(device, pin));
}

bool PhPeripheralServer::setPwmDuty(const std::string &device, int pin,
                                    float duty) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->pwm.find(std::make_pair(device, pin));
  if (it == _impl->pwm.end())
    return false;
  return it->second->setDuty(duty);
}

bool PhPeripheralServer::setPwmFrequency(const std::string &device, int pin,
                                         int frequencyHz) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->pwm.find(std::make_pair(device, pin));
  if (it == _impl->pwm.end())
    return false;
  return it->second->setFrequency(frequencyHz);
}

bool PhPeripheralServer::acquireI2c(const std::string &device,
                                    const PhI2cConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const auto key = std::make_pair(device, config.bus);
  if (_impl->i2c.contains(key))
    return false;
  const auto [provider, localId] = _impl->resolveProvider(device);
  if (!provider)
    return false;
  auto bus = provider->openI2c(localId, config);
  if (!bus)
    return false;
  _impl->i2c.emplace(key, std::move(bus));
  return true;
}

void PhPeripheralServer::releaseI2c(const std::string &device, int bus) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->i2c.erase(std::make_pair(device, bus));
}

bool PhPeripheralServer::isI2cAcquired(const std::string &device,
                                       int bus) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->i2c.contains(std::make_pair(device, bus));
}

bool PhPeripheralServer::i2cTransfer(const std::string &device, int bus,
                                     int address, const std::string &tx,
                                     std::string &rx, size_t readLength) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->i2c.find(std::make_pair(device, bus));
  if (it == _impl->i2c.end())
    return false;
  return it->second->transfer(address, tx, rx, readLength);
}

bool PhPeripheralServer::acquireSpi(const std::string &device,
                                    const PhSpiConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const auto key = std::make_tuple(device, config.bus, config.cs);
  if (_impl->spi.contains(key))
    return false;
  const auto [provider, localId] = _impl->resolveProvider(device);
  if (!provider)
    return false;
  auto bus = provider->openSpi(localId, config);
  if (!bus)
    return false;
  _impl->spi.emplace(key, std::move(bus));
  return true;
}

void PhPeripheralServer::releaseSpi(const std::string &device, int bus,
                                    int cs) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->spi.erase(std::make_tuple(device, bus, cs));
}

bool PhPeripheralServer::isSpiAcquired(const std::string &device, int bus,
                                       int cs) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->spi.contains(std::make_tuple(device, bus, cs));
}

bool PhPeripheralServer::spiTransfer(const std::string &device, int bus, int cs,
                                     const std::string &tx, std::string &rx) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->spi.find(std::make_tuple(device, bus, cs));
  if (it == _impl->spi.end())
    return false;
  return it->second->transfer(tx, rx);
}

// Shared pin-header enums, reflected once for every peripheral node's editor.
PH_REGISTRATION {
  PhEnum<PhPinDirection>("PinDirection")
      .module("Peripheral")
      .value("Input", PhPinDirection::Input)
      .value("Output", PhPinDirection::Output);
  PhEnum<PhPinPull>("PinPull")
      .module("Peripheral")
      .value("None", PhPinPull::None)
      .value("Up", PhPinPull::Up)
      .value("Down", PhPinPull::Down);
  PhEnum<PhPinDrive>("PinDrive")
      .module("Peripheral")
      .value("PushPull", PhPinDrive::PushPull)
      .value("OpenDrain", PhPinDrive::OpenDrain)
      .value("OpenSource", PhPinDrive::OpenSource);
  PhEnum<PhPinEdge>("PinEdge")
      .module("Peripheral")
      .value("None", PhPinEdge::None)
      .value("Rising", PhPinEdge::Rising)
      .value("Falling", PhPinEdge::Falling)
      .value("Both", PhPinEdge::Both);
}

PH_REGISTRATION {
  PhType<PhPeripheralServer>("PeripheralServer")
      .module("Peripheral")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhPeripheralServer::hasProvider)
      .params({"name"})
      .method("getProviderNames", &PhPeripheralServer::getProviderNames)
      .method("resolveDevice", &PhPeripheralServer::resolveDevice)
      .params({"deviceId"});
}
