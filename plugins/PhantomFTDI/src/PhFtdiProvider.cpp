#include "PhFtdiProvider.hpp"

#include <core/PhLog.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhFtdiDevice.hpp"
#include "PhFtdiSettings.hpp"

#include <map>
#include <mutex>
#include <utility>

namespace {

// A claim on one pin. Holding the device by shared_ptr is what keeps the USB
// channel open: when the last handle on a channel is destroyed the channel is
// closed, with no reference counting of its own to get wrong.
class FtdiGpioLine : public PhGpioLine {
public:
  FtdiGpioLine(std::shared_ptr<PhFtdiDevice> device, int bit)
      : _device(std::move(device)), _bit(bit) {}
  ~FtdiGpioLine() override { _device->releaseGpio(_bit); }

  bool write(bool level) override { return _device->writeGpio(_bit, level); }
  bool read(bool &level) override { return _device->readGpio(_bit, level); }

private:
  std::shared_ptr<PhFtdiDevice> _device;
  int _bit;
};

class FtdiSpiBus : public PhSpiBus {
public:
  FtdiSpiBus(std::shared_ptr<PhFtdiDevice> device, int cs)
      : _device(std::move(device)), _cs(cs) {}
  ~FtdiSpiBus() override { _device->releaseSpi(_cs); }

  bool transfer(const std::string &tx, std::string &rx) override {
    return _device->spiTransfer(_cs, tx, rx);
  }

private:
  std::shared_ptr<PhFtdiDevice> _device;
  int _cs;
};

class FtdiI2cBus : public PhI2cBus {
public:
  explicit FtdiI2cBus(std::shared_ptr<PhFtdiDevice> device)
      : _device(std::move(device)) {}
  ~FtdiI2cBus() override { _device->releaseI2c(); }

  bool transfer(int address, const std::string &tx, std::string &rx,
                size_t readLength) override {
    return _device->i2cTransfer(address, tx, rx, readLength);
  }

private:
  std::shared_ptr<PhFtdiDevice> _device;
};

} // namespace

struct PhFtdiProvider::Impl {
  mutable std::mutex mutex;

  bool scanned = false;
  std::vector<PhFtdiDeviceInfo> devices;

  // weak, so that the channel closes with the last handle rather than being
  // held for as long as the plugin is loaded. Keyed by device as well as
  // channel: channel A of one cable is not channel A of the next one.
  std::map<std::pair<std::string, int>, std::weak_ptr<PhFtdiDevice>> channels;

  void scanLocked() {
    scanned = true;

    std::vector<std::string> extraIds;
    if (const auto *settings = PhSettingsServer::section<PhFtdiSettings>())
      extraIds = settings->extraIds;

    devices = phFtdiEnumerate(extraIds);
    if (devices.empty()) {
      PH_LOG_INFO("ftdi: no FTDI device attached");
      return;
    }
    for (const PhFtdiDeviceInfo &device : devices)
      PH_LOG_INFO("ftdi: {} ({}), {} channel(s)",
                  phFtdiChipInfo(device.chip).name, device.id(),
                  phFtdiChipInfo(device.chip).channels);
  }

  void ensureScannedLocked() {
    if (!scanned)
      scanLocked();
  }

  // The part an id names, or nothing. An id that was valid when the scene was
  // authored may name a cable that is no longer plugged in, which is a device
  // that is not there rather than some other device.
  const PhFtdiDeviceInfo *findLocked(const std::string &deviceId) {
    ensureScannedLocked();
    for (const PhFtdiDeviceInfo &device : devices)
      if (device.id() == deviceId)
        return &device;
    return nullptr;
  }

  std::shared_ptr<PhFtdiDevice> channelLocked(const std::string &deviceId,
                                              int channel) {
    const PhFtdiDeviceInfo *found = findLocked(deviceId);
    if (!found) {
      PH_LOG_WARN("ftdi: no device '{}' is attached", deviceId);
      return nullptr;
    }
    const PhFtdiDeviceInfo device = *found; // the scan may move underneath us
    if (channel < 0 || channel >= phFtdiChipInfo(device.chip).channels) {
      PH_LOG_WARN("ftdi: {} has no channel {}",
                  phFtdiChipInfo(device.chip).name, channel);
      return nullptr;
    }

    const auto key = std::make_pair(deviceId, channel);
    if (const auto entry = channels.find(key); entry != channels.end()) {
      if (auto open = entry->second.lock())
        return open;
    }

    auto io = phFtdiOpenIo(device, channel);
    if (!io)
      return nullptr;
    auto opened =
        std::make_shared<PhFtdiDevice>(std::move(io), device.chip, channel);
    if (!opened->open())
      return nullptr;
    channels[key] = opened;
    return opened;
  }
};

PhFtdiProvider::PhFtdiProvider() : _impl(std::make_shared<Impl>()) {}

PhFtdiProvider::~PhFtdiProvider() = default;

std::shared_ptr<PhFtdiProvider> PhFtdiProvider::shared() {
  static std::mutex mutex;
  static std::weak_ptr<PhFtdiProvider> instance;
  std::lock_guard<std::mutex> lock(mutex);
  auto provider = instance.lock();
  if (!provider) {
    provider = std::make_shared<PhFtdiProvider>();
    instance = provider;
  }
  return provider;
}

std::vector<PhPinInfo> PhFtdiProvider::pinMap(const std::string &device) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  const PhFtdiDeviceInfo *found = _impl->findLocked(device);
  return found ? phFtdiPinMap(found->chip) : std::vector<PhPinInfo>{};
}

std::unique_ptr<PhGpioLine>
PhFtdiProvider::openGpio(const std::string &device, int pin,
                         const PhGpioConfig &config) {
  if (pin < 0)
    return nullptr;
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto channel = _impl->channelLocked(device, phFtdiChannelOf(pin));
  if (!channel || !channel->claimGpio(phFtdiBitOf(pin), config))
    return nullptr;
  return std::make_unique<FtdiGpioLine>(std::move(channel), phFtdiBitOf(pin));
}

std::unique_ptr<PhSpiBus> PhFtdiProvider::openSpi(const std::string &device,
                                                  const PhSpiConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto channel = _impl->channelLocked(device, config.bus);
  if (!channel || !channel->claimSpi(config))
    return nullptr;
  return std::make_unique<FtdiSpiBus>(std::move(channel), config.cs);
}

std::unique_ptr<PhI2cBus> PhFtdiProvider::openI2c(const std::string &device,
                                                  const PhI2cConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto channel = _impl->channelLocked(device, config.bus);
  if (!channel || !channel->claimI2c(config))
    return nullptr;
  return std::make_unique<FtdiI2cBus>(std::move(channel));
}

std::vector<PhFtdiDeviceInfo> PhFtdiProvider::devices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->ensureScannedLocked();
  return _impl->devices;
}

void PhFtdiProvider::rescan() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->scanLocked();
}
