#pragma once

#include <audio/device/PhAudioBackend.hpp>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

class PhAsioHost;

// Audio interfaces through their ASIO drivers.
//
// A device is a driver, and its id is the name the driver is installed under
// ("asio:" in front of it once the server has spelled it). There is no
// default: a driver is somebody's choice, never what an empty id means.
//
// Every driver is listed in every direction, because what a driver has cannot
// be asked without loading it and only one can be loaded. One that turns out
// to have no inputs says so when it is opened to record.
class PhAsioBackend : public PhAudioBackend {
private:
  std::shared_ptr<PhAsioHost> _host;
  // What each driver said it has the last time it was open here: inputs,
  // outputs. All a list of devices can show without loading them.
  mutable std::mutex _mutex;
  mutable std::map<std::string, std::pair<int, int>> _known;
  std::map<std::string, int> _rates;

public:
  static constexpr const char *kName = "asio";

  PhAsioBackend();
  ~PhAsioBackend() override;

  std::string name() const override { return kName; }
  std::string displayName() const override { return "ASIO"; }

  std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection direction) const override;

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override;

  bool showControlPanel(const std::string &deviceId) override;
};
