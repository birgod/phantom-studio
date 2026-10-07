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
    std::shared_ptr<Present> held;
    Device(const PhAudioDeviceDesc &desc, std::string local,
           std::shared_ptr<Present> attached, std::shared_ptr<Present> open,
           int inputs)
        : PhNullAudioDevice(desc.format, desc.direction, desc.callback, inputs),
          id(std::move(local)), present(std::move(attached)),
          held(std::move(open)) {
      held->push_back(id);
    }
    ~Device() override {
      const auto mine = std::find(held->begin(), held->end(), id);
      if (mine != held->end())
        held->erase(mine);
    }
    std::string name() const override { return id; }
    bool isLost() const override {
      return std::find(present->begin(), present->end(), id) == present->end();
    }
  };

  std::string _name;
  std::shared_ptr<Present> _devices = std::make_shared<Present>();
  std::shared_ptr<Present> _held = std::make_shared<Present>();

public:
  std::string lastOpened;
  int opens = 0;
  // The device most recently opened, for a test to pump. Valid while the
  // server keeps it open.
  PhNullAudioDevice *last = nullptr;
  // How many of this backend's devices are open right now.
  int openCount() const { return static_cast<int>(_held->size()); }
  // How many channels its devices have, as hardware does. 0 for a device with
  // no width of its own, which is as wide as it is asked to be.
  int hardwareChannels = 0;
  // Whether a device opens both ways, as one driver that both plays and
  // records does, and how many channels it then records. Off, it is the host
  // that names a card's two halves apart: asked for both, it opens neither.
  bool duplex = false;
  int hardwareInputs = 0;
  // Whether a device can be open twice at once. A driver that gives itself to
  // one client refuses the second -- including this process's own.
  bool exclusive = false;
  // Devices that are listed and will not open: held by another application.
  std::vector<std::string> busy;
  // How many times a device's settings window was asked for.
  int panels = 0;
  // How each device was last asked for, in order: what a test reads to see
  // that an output was opened both ways rather than twice.
  std::vector<PhAudioDirection> asked;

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

  bool showControlPanel(const std::string &deviceId) override {
    if (std::find(_devices->begin(), _devices->end(), deviceId) ==
        _devices->end())
      return false;
    ++panels;
    return true;
  }

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override {
    if (!desc.callback || _devices->empty())
      return nullptr;
    const std::string local =
        desc.deviceId.empty() ? _devices->front() : desc.deviceId;
    if (std::find(_devices->begin(), _devices->end(), local) == _devices->end())
      return nullptr;
    asked.push_back(desc.direction);
    if (std::find(busy.begin(), busy.end(), local) != busy.end())
      return nullptr;
    if (desc.direction == PhAudioDirection::Duplex && !duplex)
      return nullptr;
    if (exclusive &&
        std::find(_held->begin(), _held->end(), local) != _held->end())
      return nullptr;
    lastOpened = local;
    ++opens;
    PhAudioDeviceDesc opened = desc;
    if (hardwareChannels > 0)
      opened.format.channels = hardwareChannels;
    else if (opened.format.channels <= 0)
      opened.format.channels = PhAudioFormat{}.channels;
    auto device = std::make_unique<Device>(opened, local, _devices, _held,
                                           hardwareInputs);
    last = device.get();
    return device;
  }
};
