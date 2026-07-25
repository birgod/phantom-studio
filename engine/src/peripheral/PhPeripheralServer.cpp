#include "PhPeripheralServer.hpp"
#include "PhMockPeripheralProvider.hpp"
#include "PhPeripheralProvider.hpp"
#include "PhReflection.hpp"
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

struct PhPeripheralServer::Impl {
  mutable std::mutex mutex;
  std::unordered_map<std::string, std::shared_ptr<PhPeripheralProvider>>
      providers;
  std::string active;
  // Open GPIO lines / PWM channels keyed by logical pin. Ordered maps so
  // ownership is easy to reason about; access is guarded by `mutex`.
  std::map<int, std::unique_ptr<PhGpioLine>> lines;
  std::map<int, std::unique_ptr<PhPwmChannel>> pwm;
  std::map<int, std::unique_ptr<PhI2cBus>> i2c;                 // keyed by bus
  std::map<std::pair<int, int>, std::unique_ptr<PhSpiBus>> spi; // (bus, cs)

  void clearHandles() {
    spi.clear();
    i2c.clear();
    pwm.clear();
    lines.clear();
  }

  PhPeripheralProvider *activeProvider() const {
    auto it = providers.find(active);
    return it != providers.end() ? it->second.get() : nullptr;
  }
};

PhPeripheralServer::PhPeripheralServer() : _impl(std::make_unique<Impl>()) {}
PhPeripheralServer::~PhPeripheralServer() { finalize(); }

bool PhPeripheralServer::initialize() {
  // Always have a working backend so graphs run on a desktop with no hardware.
  // A hardware plugin registers a real provider later and becomes active.
  registerProvider(std::make_shared<PhMockPeripheralProvider>());
  return true;
}

void PhPeripheralServer::finalize() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->clearHandles(); // release every held device before their provider
  _impl->providers.clear();
  _impl->active.clear();
}

void PhPeripheralServer::registerProvider(
    const std::shared_ptr<PhPeripheralProvider> &provider) {
  if (!provider)
    return;
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const std::string name = provider->name();
  _impl->providers[name] = provider;
  // First provider of any kind becomes active; a later real (non-mock) provider
  // takes over from the mock automatically.
  if (_impl->active.empty() ||
      (_impl->active == PhMockPeripheralProvider::kName &&
       name != PhMockPeripheralProvider::kName))
    _impl->active = name;
}

void PhPeripheralServer::unregisterProvider(const std::string &name) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->providers.erase(name);
  if (_impl->active == name) {
    _impl->clearHandles(); // handles belong to the departing provider
    _impl->active = _impl->providers.empty() ? std::string{}
                                             : _impl->providers.begin()->first;
  }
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

void PhPeripheralServer::setActiveProvider(const std::string &name) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!_impl->providers.contains(name) || _impl->active == name)
    return;
  _impl->clearHandles(); // handles belong to the previously active provider
  _impl->active = name;
}

std::string PhPeripheralServer::getActiveProviderName() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->active;
}

PhBoardInfo PhPeripheralServer::board() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  PhPeripheralProvider *provider = _impl->activeProvider();
  return provider ? provider->board() : PhBoardInfo{};
}

bool PhPeripheralServer::acquireGpio(int pin, const PhGpioConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (_impl->lines.contains(pin))
    return false; // exclusive: already held
  PhPeripheralProvider *provider = _impl->activeProvider();
  if (!provider)
    return false;
  auto line = provider->openGpio(pin, config);
  if (!line)
    return false;
  _impl->lines.emplace(pin, std::move(line));
  return true;
}

void PhPeripheralServer::releaseGpio(int pin) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->lines.erase(pin);
}

bool PhPeripheralServer::isGpioAcquired(int pin) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->lines.contains(pin);
}

bool PhPeripheralServer::writeGpio(int pin, bool level) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->lines.find(pin);
  if (it == _impl->lines.end())
    return false;
  return it->second->write(level);
}

bool PhPeripheralServer::readGpio(int pin, bool &level) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->lines.find(pin);
  if (it == _impl->lines.end())
    return false;
  return it->second->read(level);
}

bool PhPeripheralServer::acquirePwm(int pin, const PhPwmConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (_impl->pwm.contains(pin))
    return false; // exclusive: already held
  PhPeripheralProvider *provider = _impl->activeProvider();
  if (!provider)
    return false;
  auto channel = provider->openPwm(pin, config);
  if (!channel)
    return false; // provider has no PWM for this pin
  channel->enable(true);
  _impl->pwm.emplace(pin, std::move(channel));
  return true;
}

void PhPeripheralServer::releasePwm(int pin) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->pwm.erase(pin);
}

bool PhPeripheralServer::isPwmAcquired(int pin) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->pwm.contains(pin);
}

bool PhPeripheralServer::setPwmDuty(int pin, float duty) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->pwm.find(pin);
  if (it == _impl->pwm.end())
    return false;
  return it->second->setDuty(duty);
}

bool PhPeripheralServer::setPwmFrequency(int pin, int frequencyHz) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->pwm.find(pin);
  if (it == _impl->pwm.end())
    return false;
  return it->second->setFrequency(frequencyHz);
}

bool PhPeripheralServer::acquireI2c(const PhI2cConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (_impl->i2c.contains(config.bus))
    return false;
  PhPeripheralProvider *provider = _impl->activeProvider();
  if (!provider)
    return false;
  auto bus = provider->openI2c(config);
  if (!bus)
    return false;
  _impl->i2c.emplace(config.bus, std::move(bus));
  return true;
}

void PhPeripheralServer::releaseI2c(int bus) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->i2c.erase(bus);
}

bool PhPeripheralServer::isI2cAcquired(int bus) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->i2c.contains(bus);
}

bool PhPeripheralServer::i2cTransfer(int bus, int address,
                                     const std::string &tx, std::string &rx,
                                     size_t readLength) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->i2c.find(bus);
  if (it == _impl->i2c.end())
    return false;
  return it->second->transfer(address, tx, rx, readLength);
}

bool PhPeripheralServer::acquireSpi(const PhSpiConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const auto key = std::make_pair(config.bus, config.cs);
  if (_impl->spi.contains(key))
    return false;
  PhPeripheralProvider *provider = _impl->activeProvider();
  if (!provider)
    return false;
  auto bus = provider->openSpi(config);
  if (!bus)
    return false;
  _impl->spi.emplace(key, std::move(bus));
  return true;
}

void PhPeripheralServer::releaseSpi(int bus, int cs) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->spi.erase(std::make_pair(bus, cs));
}

bool PhPeripheralServer::isSpiAcquired(int bus, int cs) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->spi.contains(std::make_pair(bus, cs));
}

bool PhPeripheralServer::spiTransfer(int bus, int cs, const std::string &tx,
                                     std::string &rx) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto it = _impl->spi.find(std::make_pair(bus, cs));
  if (it == _impl->spi.end())
    return false;
  return it->second->transfer(tx, rx);
}

// Shared pin-header enums, reflected once for every peripheral node's editor.
PH_REGISTRATION {
  PhEnum<PhPinDirection>("PinDirection")
      .module("Phantom.Peripheral")
      .value("Input", PhPinDirection::Input)
      .value("Output", PhPinDirection::Output);
  PhEnum<PhPinPull>("PinPull")
      .module("Phantom.Peripheral")
      .value("None", PhPinPull::None)
      .value("Up", PhPinPull::Up)
      .value("Down", PhPinPull::Down);
  PhEnum<PhPinDrive>("PinDrive")
      .module("Phantom.Peripheral")
      .value("PushPull", PhPinDrive::PushPull)
      .value("OpenDrain", PhPinDrive::OpenDrain)
      .value("OpenSource", PhPinDrive::OpenSource);
  PhEnum<PhPinEdge>("PinEdge")
      .module("Phantom.Peripheral")
      .value("None", PhPinEdge::None)
      .value("Rising", PhPinEdge::Rising)
      .value("Falling", PhPinEdge::Falling)
      .value("Both", PhPinEdge::Both);
}

PH_REGISTRATION {
  PhType<PhPeripheralServer>("PhPeripheralServer")
      .module("Phantom.Peripheral")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhPeripheralServer::hasProvider)
      .parameter_names({"name"})
      .method("getProviderNames", &PhPeripheralServer::getProviderNames)
      .method("setActiveProvider", &PhPeripheralServer::setActiveProvider)
      .parameter_names({"name"})
      .method("getActiveProviderName",
              &PhPeripheralServer::getActiveProviderName);
}
