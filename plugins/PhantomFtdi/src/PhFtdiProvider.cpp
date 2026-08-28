#include "PhFtdiProvider.hpp"

#include "PhFtdiDevice.hpp"
#include "PhFtdiSettings.hpp"

#include <PhLog.hpp>
#include <PhSettingsServer.hpp>
#include <map>
#include <mutex>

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
  PhFtdiDeviceInfo selected;
  bool haveSelected = false;

  // weak, so that the channel closes with the last handle rather than being
  // held for as long as the plugin is loaded.
  std::map<int, std::weak_ptr<PhFtdiDevice>> channels;

  void scanLocked() {
    scanned = true;
    haveSelected = false;

    std::string wanted;
    std::vector<std::string> extraIds;
    if (const auto *settings = PhSettingsServer::section<PhFtdiSettings>()) {
      wanted = settings->device;
      extraIds = settings->extraIds;
    }

    devices = phFtdiEnumerate(extraIds);
    for (const PhFtdiDeviceInfo &device : devices) {
      if (!phFtdiMatches(device, wanted))
        continue;
      selected = device;
      haveSelected = true;
      break;
    }

    if (!haveSelected) {
      if (devices.empty())
        PH_LOG_INFO("ftdi: no FTDI device attached");
      else
        PH_LOG_WARN("ftdi: none of the {} attached devices matches '{}'",
                    devices.size(), wanted);
      return;
    }
    PH_LOG_INFO("ftdi: driving {} ({}), {} channel(s)",
                phFtdiChipInfo(selected.chip).name, selected.id(),
                phFtdiChipInfo(selected.chip).channels);
  }

  void ensureScannedLocked() {
    if (!scanned)
      scanLocked();
  }

  std::shared_ptr<PhFtdiDevice> channelLocked(int channel) {
    ensureScannedLocked();
    if (!haveSelected)
      return nullptr;
    if (channel < 0 || channel >= phFtdiChipInfo(selected.chip).channels) {
      PH_LOG_WARN("ftdi: {} has no channel {}",
                  phFtdiChipInfo(selected.chip).name, channel);
      return nullptr;
    }

    if (const auto entry = channels.find(channel); entry != channels.end()) {
      if (auto device = entry->second.lock())
        return device;
    }

    auto io = phFtdiOpenIo(selected, channel);
    if (!io)
      return nullptr;
    auto device =
        std::make_shared<PhFtdiDevice>(std::move(io), selected.chip, channel);
    if (!device->open())
      return nullptr;
    channels[channel] = device;
    return device;
  }
};

PhFtdiProvider::PhFtdiProvider() : _impl(std::make_shared<Impl>()) {}

PhFtdiProvider::~PhFtdiProvider() = default;

std::string PhFtdiProvider::name() const { return kName; }

PhBoardInfo PhFtdiProvider::board() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->ensureScannedLocked();
  if (!_impl->haveSelected)
    return {};

  // The model is what the user reads off the part, not what we call the
  // silicon: with three identical cables the serial is the only thing that
  // tells the rows apart.
  const PhFtdiDeviceInfo &device = _impl->selected;
  std::string model = phFtdiChipInfo(device.chip).name;
  if (!device.description.empty())
    model = device.description;
  if (!device.serial.empty())
    model += " (" + device.serial + ")";
  return phFtdiBoardInfo(device.chip, model);
}

std::unique_ptr<PhGpioLine>
PhFtdiProvider::openGpio(int pin, const PhGpioConfig &config) {
  if (pin < 0)
    return nullptr;
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto device = _impl->channelLocked(phFtdiChannelOf(pin));
  if (!device || !device->claimGpio(phFtdiBitOf(pin), config))
    return nullptr;
  return std::make_unique<FtdiGpioLine>(std::move(device), phFtdiBitOf(pin));
}

std::unique_ptr<PhSpiBus> PhFtdiProvider::openSpi(const PhSpiConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto device = _impl->channelLocked(config.bus);
  if (!device || !device->claimSpi(config))
    return nullptr;
  return std::make_unique<FtdiSpiBus>(std::move(device), config.cs);
}

std::unique_ptr<PhI2cBus> PhFtdiProvider::openI2c(const PhI2cConfig &config) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto device = _impl->channelLocked(config.bus);
  if (!device || !device->claimI2c(config))
    return nullptr;
  return std::make_unique<FtdiI2cBus>(std::move(device));
}

std::vector<PhFtdiDeviceInfo> PhFtdiProvider::devices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->ensureScannedLocked();
  return _impl->devices;
}

PhFtdiDeviceInfo PhFtdiProvider::selectedDevice() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->ensureScannedLocked();
  return _impl->haveSelected ? _impl->selected : PhFtdiDeviceInfo{};
}

void PhFtdiProvider::rescan() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->scanLocked();
}
