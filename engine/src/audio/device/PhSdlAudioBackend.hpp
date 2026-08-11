#pragma once

#include "PhApi.hpp"
#include "PhAudioBackend.hpp"

// Builtin device layer, on every platform the engine targets.
//
// SDL is already the engine's window / GPU / input dependency, so this backend
// costs no new one. Its ceiling is the reason PhAudioBackend exists: no ASIO,
// and WASAPI in shared mode only, which puts Windows at 10-30ms round trip
// while macOS and Linux reach ~5ms through the same code.
class PH_API PhSdlAudioBackend : public PhAudioBackend {
public:
  static constexpr const char *kName = "sdl";

  std::string name() const override { return kName; }
  std::string displayName() const override { return "SDL3"; }

  std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection direction) const override;

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override;
};
