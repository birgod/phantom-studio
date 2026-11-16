#pragma once

#include "audio/device/PhAudioBackend.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Builtin device layer, on every platform the engine targets: WASAPI, Core
// Audio, and on Linux whichever of PulseAudio / ALSA / JACK answers first.
//
// Only miniaudio's device I/O is compiled. Its mixer, node graph and decoders
// are left out, because the engine has its own and two of each would have to
// be kept agreeing.
//
// A device is always opened at the channel count the hardware has, and its
// callback is that wide: format().channels is the hardware's, whatever was
// asked for. Asking the library for a different count would have it fold or
// spread channels by speaker position, which is the one thing an interface
// with eight discrete outputs must never have done to it. What goes on which
// of those channels is PhAudioServer's to say (its routes), not this layer's.
//
// A device opens both ways (PhAudioDirection::Duplex) when the host lists it
// under one id in both directions: Core Audio, ALSA, JACK. PulseAudio and
// WASAPI name a card's two halves apart and stream them apart, so there the
// two directions are two devices and meet where two devices always do.
class PH_API PhMiniaudioBackend : public PhAudioBackend {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  static constexpr const char *kName = "miniaudio";

  // `host` names one host API ("PulseAudio", "ALSA", "JACK", "WASAPI",
  // "Core Audio", "Null"; case does not matter). Empty takes the first one
  // this machine has.
  //
  // "Null" is miniaudio's own device with no hardware: it runs a real audio
  // thread on a timer, which is what lets a test exercise this class on a
  // machine with no sound card. It is never picked unless named, so "is a
  // device open" stays an honest question.
  explicit PhMiniaudioBackend(const std::string &host = {});
  ~PhMiniaudioBackend() override;

  std::string name() const override { return kName; }
  // The host API in use ("PulseAudio"), or empty when none answered.
  std::string displayName() const override;

  std::vector<PhAudioDeviceInfo>
  enumerateDevices(PhAudioDirection direction) const override;

  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) override;
};
