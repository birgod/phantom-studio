#pragma once

// Devices with no hardware behind them, for tests of what the audio server
// does with devices: which it opens, what it does when one goes away.

#include <PhAudioBackend.hpp>
#include <PhNullAudioBackend.hpp>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

// A backend with a list of devices, the first of which is its default. It
// opens exactly what it is asked for or nothing, which is the contract the
// server's routing is written against. A device can be pulled out
// (detach) and put back (attach), the way hardware is.
class FakeBackend : public PhAudioBackend {
private:
  using Present = std::vector<std::string>;

  struct Device : public PhNullAudioDevice {
    std::string id;
    std::shared_ptr<Present> present;
    Device(const PhAudioDeviceDesc &desc, std::string local,
           std::shared_ptr<Present> attached)
        : PhNullAudioDevice(desc.format, desc.direction, desc.callback),
          id(std::move(local)), present(std::move(attached)) {}
    std::string name() const override { return id; }
    bool isLost() const override {
      return std::find(present->begin(), present->end(), id) == present->end();
    }
  };

  std::string _name;
  std::shared_ptr<Present> _devices = std::make_shared<Present>();

public:
  std::string lastOpened;
  int opens = 0;
  // The device most recently opened, for a test to pump. Valid while the
  // server keeps it open.
  PhNullAudioDevice *last = nullptr;
  // How many channels its devices have, as hardware does. 0 for a device with
  // no width of its own, which is as wide as it is asked to be.
  int hardwareChannels = 0;

  template <typename... Ids>
  explicit FakeBackend(std::string name, Ids... devices)
      : _name(std::move(name)) {
    (_devices->push_back(std::string(devices)), ...);
  }

  void detach(const std::string &id) { std::erase(*_devices, id); }
  void attach(const std::string &id) { _devices->push_back(id); }

  std::string name() const override { return _name; }
  std::string displayName() const override { return "Fake " + _name; }

  std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection) const override {
    std::vector<PhAudioDeviceInfo> devices;
    for (const std::string &id : *_devices) {
      PhAudioDeviceInfo info;
      info.id = id;
      info.name = id;
      info.channels = hardwareChannels > 0 ? hardwareChannels : 2;
      info.isDefault = devices.empty();
      devices.push_back(std::move(info));
    }
    return devices;
  }

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override {
    if (!desc.callback || _devices->empty())
      return nullptr;
    const std::string local =
        desc.deviceId.empty() ? _devices->front() : desc.deviceId;
    if (std::find(_devices->begin(), _devices->end(), local) == _devices->end())
      return nullptr;
    lastOpened = local;
    ++opens;
    PhAudioDeviceDesc opened = desc;
    if (hardwareChannels > 0)
      opened.format.channels = hardwareChannels;
    else if (opened.format.channels <= 0)
      opened.format.channels = PhAudioFormat{}.channels;
    auto device = std::make_unique<Device>(opened, local, _devices);
    last = device.get();
    return device;
  }
};
