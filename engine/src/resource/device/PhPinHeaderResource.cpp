#include "resource/device/PhPinHeaderResource.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "device/pin/PhPinHandles.hpp"
#include "reflection/PhReflection.hpp"

#include <map>
#include <mutex>
#include <utility>
#include <variant>

namespace {

// One claim: what was asked for, and the handle it is open on (null between a
// pinsChanged() and its next use).
template <typename Handle, typename Config> struct Claim {
  Config config;
  std::unique_ptr<Handle> handle;
};

} // namespace

struct PhPinHeaderResource::Impl {
  // The service. Holds the header weakly: a consumer may keep the service
  // after the device is gone, and then simply gets "not there".
  class Access : public PhPinAccess {
  public:
    explicit Access(std::weak_ptr<Impl> impl)
        : PhPinAccess("Pins"), _impl(std::move(impl)) {}

    std::vector<PhPinInfo> pins() const override {
      auto impl = _impl.lock();
      if (!impl)
        return {};
      std::lock_guard<std::mutex> lock(impl->mutex);
      return impl->owner ? impl->owner->pinMap() : std::vector<PhPinInfo>{};
    }

    bool acquireGpio(int pin, const PhGpioConfig &config) override {
      return with([&](Impl &impl) {
        return impl.acquire(
            impl.gpio, pin, config,
            [&](PhPinHeaderResource &h) { return h.openGpio(pin, config); });
      });
    }
    void releaseGpio(int pin) override {
      with([&](Impl &impl) { return impl.gpio.erase(pin) > 0; });
    }
    bool isGpioAcquired(int pin) const override {
      return with([&](Impl &impl) { return impl.gpio.contains(pin); });
    }
    bool writeGpio(int pin, bool level) override {
      return with([&](Impl &impl) {
        auto *line = impl.use(
            impl.gpio, pin, [&](PhPinHeaderResource &h, const PhGpioConfig &c) {
              return h.openGpio(pin, c);
            });
        return line && line->write(level);
      });
    }
    bool readGpio(int pin, bool &level) override {
      return with([&](Impl &impl) {
        auto *line = impl.use(
            impl.gpio, pin, [&](PhPinHeaderResource &h, const PhGpioConfig &c) {
              return h.openGpio(pin, c);
            });
        return line && line->read(level);
      });
    }

    bool acquirePwm(int pin, const PhPwmConfig &config) override {
      return with([&](Impl &impl) {
        return impl.acquire(impl.pwm, pin, config, [&](PhPinHeaderResource &h) {
          return openPwmEnabled(h, pin, config);
        });
      });
    }
    void releasePwm(int pin) override {
      with([&](Impl &impl) { return impl.pwm.erase(pin) > 0; });
    }
    bool isPwmAcquired(int pin) const override {
      return with([&](Impl &impl) { return impl.pwm.contains(pin); });
    }
    bool setPwmDuty(int pin, float duty) override {
      return with([&](Impl &impl) {
        auto it = impl.pwm.find(pin);
        if (it == impl.pwm.end())
          return false;
        it->second.config.duty = duty; // what a reopen starts from
        auto *channel = impl.use(
            impl.pwm, pin, [&](PhPinHeaderResource &h, const PhPwmConfig &c) {
              return openPwmEnabled(h, pin, c);
            });
        return channel && channel->setDuty(duty);
      });
    }
    bool setPwmFrequency(int pin, int frequencyHz) override {
      return with([&](Impl &impl) {
        auto it = impl.pwm.find(pin);
        if (it == impl.pwm.end())
          return false;
        it->second.config.frequencyHz = frequencyHz;
        auto *channel = impl.use(
            impl.pwm, pin, [&](PhPinHeaderResource &h, const PhPwmConfig &c) {
              return openPwmEnabled(h, pin, c);
            });
        return channel && channel->setFrequency(frequencyHz);
      });
    }

    bool acquireAnalog(int pin) override {
      return with([&](Impl &impl) {
        return impl.acquire(
            impl.analog, pin, std::monostate{},
            [&](PhPinHeaderResource &h) { return h.openAnalog(pin); });
      });
    }
    void releaseAnalog(int pin) override {
      with([&](Impl &impl) { return impl.analog.erase(pin) > 0; });
    }
    bool isAnalogAcquired(int pin) const override {
      return with([&](Impl &impl) { return impl.analog.contains(pin); });
    }
    bool readAnalog(int pin, float &level) override {
      return with([&](Impl &impl) {
        auto *input = impl.use(impl.analog, pin,
                               [&](PhPinHeaderResource &h, std::monostate) {
                                 return h.openAnalog(pin);
                               });
        return input && input->read(level);
      });
    }

    bool acquireI2c(const PhI2cConfig &config) override {
      return with([&](Impl &impl) {
        return impl.acquire(
            impl.i2c, config.bus, config,
            [&](PhPinHeaderResource &h) { return h.openI2c(config); });
      });
    }
    void releaseI2c(int bus) override {
      with([&](Impl &impl) { return impl.i2c.erase(bus) > 0; });
    }
    bool isI2cAcquired(int bus) const override {
      return with([&](Impl &impl) { return impl.i2c.contains(bus); });
    }
    bool i2cTransfer(int bus, int address, const std::string &tx,
                     std::string &rx, size_t readLength) override {
      return with([&](Impl &impl) {
        auto *handle = impl.use(
            impl.i2c, bus, [](PhPinHeaderResource &h, const PhI2cConfig &c) {
              return h.openI2c(c);
            });
        return handle && handle->transfer(address, tx, rx, readLength);
      });
    }

    bool acquireSpi(const PhSpiConfig &config) override {
      return with([&](Impl &impl) {
        return impl.acquire(
            impl.spi, std::make_pair(config.bus, config.cs), config,
            [&](PhPinHeaderResource &h) { return h.openSpi(config); });
      });
    }
    void releaseSpi(int bus, int cs) override {
      with([&](Impl &impl) {
        return impl.spi.erase(std::make_pair(bus, cs)) > 0;
      });
    }
    bool isSpiAcquired(int bus, int cs) const override {
      return with([&](Impl &impl) {
        return impl.spi.contains(std::make_pair(bus, cs));
      });
    }
    bool spiTransfer(int bus, int cs, const std::string &tx,
                     std::string &rx) override {
      return with([&](Impl &impl) {
        auto *handle =
            impl.use(impl.spi, std::make_pair(bus, cs),
                     [](PhPinHeaderResource &h, const PhSpiConfig &c) {
                       return h.openSpi(c);
                     });
        return handle && handle->transfer(tx, rx);
      });
    }

  private:
    // Run `fn` on the header with its lock held; false when it is gone.
    template <typename Fn> bool with(Fn &&fn) const {
      auto impl = _impl.lock();
      if (!impl)
        return false;
      std::lock_guard<std::mutex> lock(impl->mutex);
      return fn(*impl);
    }

    // A channel is claimed running: what it was asked for is a duty to put
    // out, not a channel to leave idle.
    static std::unique_ptr<PhPwmChannel>
    openPwmEnabled(PhPinHeaderResource &header, int pin,
                   const PhPwmConfig &config) {
      auto channel = header.openPwm(pin, config);
      if (channel)
        channel->enable(true);
      return channel;
    }

    std::weak_ptr<Impl> _impl;
  };

  // Every call goes through this one lock, hardware included: a header is
  // one set of registers, and two transfers interleaved on it are neither.
  mutable std::mutex mutex;
  PhPinHeaderResource *owner = nullptr; // null once its handles are closed
  bool enabled = false;

  std::map<int, Claim<PhGpioLine, PhGpioConfig>> gpio;
  std::map<int, Claim<PhPwmChannel, PhPwmConfig>> pwm;
  std::map<int, Claim<PhAnalogInput, std::monostate>> analog;
  std::map<int, Claim<PhI2cBus, PhI2cConfig>> i2c;
  std::map<std::pair<int, int>, Claim<PhSpiBus, PhSpiConfig>> spi;

  template <typename Map, typename Key, typename Config, typename Open>
  bool acquire(Map &claims, const Key &key, const Config &config, Open &&open) {
    if (!owner || claims.contains(key))
      return false; // gone, or exclusive: already held
    auto handle = open(*owner);
    if (!handle)
      return false;
    auto &claim = claims[key];
    claim.config = config;
    claim.handle = std::move(handle);
    return true;
  }

  // The handle behind a claim, reopened with what the claim asked for when
  // the header was retargeted since. Null when there is no such claim or the
  // header cannot open it now.
  template <typename Handle, typename Config, typename Key, typename Open>
  Handle *use(std::map<Key, Claim<Handle, Config>> &claims, const Key &key,
              Open &&open) {
    auto it = claims.find(key);
    if (it == claims.end() || !owner)
      return nullptr;
    if (!it->second.handle)
      it->second.handle = open(*owner, it->second.config);
    return it->second.handle.get();
  }

  void closeHandles() {
    for (auto &[key, claim] : spi)
      claim.handle.reset();
    for (auto &[key, claim] : i2c)
      claim.handle.reset();
    for (auto &[key, claim] : analog)
      claim.handle.reset();
    for (auto &[key, claim] : pwm)
      claim.handle.reset();
    for (auto &[key, claim] : gpio)
      claim.handle.reset();
  }

  void forgetClaims() {
    spi.clear();
    i2c.clear();
    analog.clear();
    pwm.clear();
    gpio.clear();
  }
};

namespace {

// Every header whose handles may be open, for closeAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhPinHeaderResource::Impl>> g_live;

} // namespace

PhPinHeaderResource::PhPinHeaderResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setServices({std::make_shared<Impl::Access>(_impl)});
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhPinHeaderResource::~PhPinHeaderResource() { closePins(); }

std::string PhPinHeaderResource::pinOptions() const {
  return phPinOptions(pinMap());
}

void PhPinHeaderResource::closeAll(
    const std::function<bool(PhPinHeaderResource &)> &which) {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live) {
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->owner && which(*impl->owner)) {
      impl->forgetClaims();
      impl->owner = nullptr;
    }
  }
}

std::unique_ptr<PhPwmChannel>
PhPinHeaderResource::openPwm(int pin, const PhPwmConfig &) {
  (void)pin;
  return nullptr;
}

std::unique_ptr<PhAnalogInput> PhPinHeaderResource::openAnalog(int) {
  return nullptr;
}

std::unique_ptr<PhI2cBus> PhPinHeaderResource::openI2c(const PhI2cConfig &) {
  return nullptr;
}

std::unique_ptr<PhSpiBus> PhPinHeaderResource::openSpi(const PhSpiConfig &) {
  return nullptr;
}

void PhPinHeaderResource::pinsChanged() {
  bool enabled;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->closeHandles();
    enabled = _impl->enabled;
  }
  if (enabled)
    setStreaming(!pinMap().empty());
}

void PhPinHeaderResource::closePins() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->forgetClaims();
  _impl->owner = nullptr;
}

void PhPinHeaderResource::onEnable() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->enabled = true;
  }
  // A header has nothing to start: its lines open as they are claimed. That
  // it is there at all is what "running" means for it.
  setStreaming(!pinMap().empty());
}

void PhPinHeaderResource::onDisable() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->enabled = false;
    _impl->forgetClaims();
  }
  setStreaming(false);
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's header type.
  PhType<PhPinHeaderResource>("PinHeaderResource")
      .module("Resource")
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .method("pinOptions", &PhPinHeaderResource::pinOptions);
}
